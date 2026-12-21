#ifndef AVANT_GC_INTERNAL_H
#define AVANT_GC_INTERNAL_H

#include "avant_rt.h"
/* The collector implements what avant_gc.h declares for the rest of the
 * runtime (the frame type of RC1's scopes, the no-GC regions). */
#include "avant_gc.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The collector's internal header. Private to the
 * collector's units, one per concern:
 *   avant_gc_heap.c     the spaces' block lists and the block table,
 *                       object lookup, forwarding, the work list, type
 *                       maps, gc_die and gc_xrealloc
 *   avant_gc_alloc.c    block supply, bump cursors, the inline fast
 *                       path's state, avant_alloc
 *   avant_gc_los.c      the large-object space
 *   avant_gc_remset.c   the remembered set and the store barriers
 *   avant_gc_proof.c    the proof that the old heap is unchanged (the
 *                       complete collection): the log, the saved
 *                       roots, the check
 *   avant_gc_sticky.c   the young collection (S+: promotion in place
 *                       and the opportunistic young copy) and the
 *                       noted list
 *   avant_gc_mark.c     the full collection's mark and block sweep
 *   avant_gc_defrag.c   mature defragmentation, block sets
 *   avant_gc_verify.c   AVANT_GC_VERIFY's checkers
 *   avant_gc_collect.c  the driver, its policy and the environment knobs
 *   avant_gc_stats.c    AvantGcStats, the counters, AVANT_GC_STATS
 *   avant_gc_roots.c    threads, frames and root slots, quiet leaves,
 *                       pins, defer regions, the world lock
 * They fold into one avant_rt.o (runtime/build.sh), which keeps global
 * only the symbols avant_rt.exports lists, so nothing declared here
 * becomes part of the object's surface. Other
 * runtime units and user programs see avant_rt.h (the shipped ABI) and
 * avant_gc.h (what the rest of the runtime may call); never this file.
 * The collector's state is one GcHeap, gc_heap, and one GcThread per
 * thread, gc_thread; no unit keeps
 * a variable of its own, and the only free-standing variables are the
 * ones generated code or the rest of the runtime name (avant_rt.h, the
 * inline allocation path's thread-locals and counters;
 * g_avant_shared, avant_gc.h). Functions a unit shares with another
 * carry the gc_ prefix (without exception: the ten that were
 * global before the collector's split and kept their names while avant_rt.o's
 * surface was
 * frozen, work_push, fwd_get and the rest, are gc_ names and local to
 * the object now). Each block of declarations below names the unit
 * that defines it. */

/*
 * Precise Immix-family collector.
 *
 * Geometry: 32 KiB blocks, 256-byte lines. Object-start bits identify
 * headers. Tracing is precise (type maps + a shadow stack of local slots).
 *
 * Sticky Immix with an opportunistic young copy (S+): young objects are
 * allocated into free lines of mature blocks
 * and promoted in place by young collections, except that the survivors
 * of a young block that held no mature line are copied out in trace
 * order when every reference to them is precise (avant_gc_sticky.c).
 * Pinned objects never move. Objects that escape to C should be pinned.
 *
 * spawn uses 1:1 OS threads. Frames are thread-local;
 * collection and the slow path of allocation take a world lock; each
 * thread bumps in its own young hole without it.
 *
 * The field rule: what a reference may hold.
 *
 * A reference-typed field holds null, the exact start of a heap object
 * (its payload address, the header right before it) or the address of a
 * static object (one outside the committed heap: a literal in the
 * program's image); never an address inside an object. "Field" is every
 * word a type map names (EACH_REF_SLOT: a record's reference words, the
 * elements of a pointer buffer, AVANT_TYPE_PTRS, and of a by-value
 * element buffer) and so every slot of a carded buffer (EACH_CARD_SLOT).
 *
 * Root slots keep interior addresses: a frame slot, a runtime-held slot,
 * a task root, a pin, a frame slot's own location and the keep list may
 * name the inside of an object (generated code roots a field's or an
 * element's address; runtime C roots what it holds), and are resolved by
 * the start bits (gc_object_payload). A frame slot of a Ptr or an
 * address (compiler/mir/types.av, words: a root word, never a heap
 * reference word) may hold any value C gave it, a small handle among
 * them (std.regex keeps a DFA scanner's number in a Ptr(Void)): the
 * lookups take every root word as an integer until the range test
 * passes it.
 *
 * What relies on it. The traces classify a field's word by one compare
 * (gc_field_object below: the header's offset from gc_heap.base against
 * gc_heap.committed, which null and every static address fail) and the
 * header's LARGE flag, with no start-bit lookup, no chunk kind and no
 * block-in-use test: the full mark (mark_field, avant_gc_mark.c), the
 * young trace and its fix-up (trace_field, fix_field,
 * avant_gc_sticky.c), the remembered set's "names a young object"
 * (slot_names_young, avant_gc_remset.c). The
 * allocation path's late start bits rely on it too: a
 * trace that never asks a field's start bit lets a young object the
 * inline path allocated go without one until a collection promotes it
 * or a lookup by the start bits needs its block's (gc_lazy_touch).
 *
 * What must keep it. Generated code and runtime C store only null, exact
 * starts and static addresses into reference-typed words. A view of
 * part of an object (a substring, a slice) is a base reference,
 * an offset and a length, never an address inside its parent's bytes
 * stored in a reference-typed word. A type map marks a word as a
 * reference only when the word obeys this.
 *
 * The check. Under AVANT_GC_VERIFY=1 every field the verifier reads
 * before a collection (every field of every object the roots reach, and
 * of every remembered object) is tested: a field naming the inside of an
 * object stops the program with "field rule" and the holder
 * (avant_gc_verify.c, verify_field_rule); a field naming heap memory
 * where no object lives is the lost-reference check's, as before.
 */

#define ALIGN 8
#define LINE_SHIFT 8
#define BLOCK_SHIFT 15
#define CHUNK_SHIFT 22
#define LINE_SIZE (1u << LINE_SHIFT)
#define LINES_PER_BLOCK 128
#define BLOCK_SIZE (LINE_SIZE * LINES_PER_BLOCK)
#define CHUNK_SIZE (1u << CHUNK_SHIFT)
#define BLOCKS_PER_CHUNK (CHUNK_SIZE / BLOCK_SIZE)
#define START_WORDS 64
#define PAGE_SHIFT 12
#define PAGE_SIZE (1u << PAGE_SHIFT)
#define PAGES_PER_CHUNK (CHUNK_SIZE / PAGE_SIZE)
#define PAGE_WORDS (PAGES_PER_CHUNK / 64)
#define CHUNK_START_WORDS (BLOCKS_PER_CHUNK * START_WORDS)
#define HEAP_RESERVE_GB_DEFAULT 64
#define HEAP_RESERVE_GB_MIN 1
#define LOS_LIMIT 8192
/* RETAIN_CYCLES: the full collections whose use of memory beyond the live
 * bytes the retention target remembers (GcHeap.cycle_peak). */
#define RETAIN_CYCLES 4
/* Card marking for large buffers of references (gc_carded): a card is
 * 2^CARD_SHIFT bytes of heap address space, one byte
 * of the side table gc_heap.cards. Settable at build time for a
 * measurement. */
#ifndef CARD_SHIFT
#define CARD_SHIFT 6
#endif
/* 6 (64 bytes, 8 slots, one CPU cache line): finer cards cut young-GC
 * card scanning work on large mature pointer tables without raising peak
 * RSS. At most 10: each chunk's slice of the table is whole pages. */
#if CARD_SHIFT > 10
#error "CARD_SHIFT above 10: a chunk's card slice would not be whole pages"
#endif
#define CARD_SIZE (1u << CARD_SHIFT)
/* The heap's geometry above is the collector's own, and some of its names
 * are common: <linux/fs.h> defines BLOCK_SIZE as 1024, other system
 * headers PAGE_SIZE and PAGE_SHIFT. A system header included after this
 * one would replace a value with no warning (none is given for a system
 * header), and every unit that read it would see a wrong heap. So each
 * name is final: with clang a later definition of one is an error, in a
 * system header too. */
#ifdef __clang__
#pragma clang final(ALIGN)
#pragma clang final(LINE_SHIFT)
#pragma clang final(BLOCK_SHIFT)
#pragma clang final(CHUNK_SHIFT)
#pragma clang final(LINE_SIZE)
#pragma clang final(LINES_PER_BLOCK)
#pragma clang final(BLOCK_SIZE)
#pragma clang final(CHUNK_SIZE)
#pragma clang final(BLOCKS_PER_CHUNK)
#pragma clang final(START_WORDS)
#pragma clang final(PAGE_SHIFT)
#pragma clang final(PAGE_SIZE)
#pragma clang final(PAGES_PER_CHUNK)
#pragma clang final(PAGE_WORDS)
#pragma clang final(CHUNK_START_WORDS)
#pragma clang final(LOS_LIMIT)
#pragma clang final(CARD_SHIFT)
#pragma clang final(CARD_SIZE)
#pragma clang diagnostic error "-Wfinal-macro"
#endif
#define SCALAR_LOS_MIN 6144
_Static_assert(SCALAR_LOS_MIN == AVANT_GC_BYTES_LARGE, "avant_gc.h's large Bytes size is SCALAR_LOS_MIN");
/* The default young budget: 4 MiB, chosen among 4, 8 and 16 MiB on the
 * final collector (LangArena prod at each: total wall time 42.29 /
 * 42.53 / 42.67 s, average RSS 28.27 / 28.21 / 29.02 MB, worst memory
 * multiplier of the memory-heavy rows 2.57 / 3.62 / 3.74).
 * Settable at build time for a measurement. */
#ifndef YOUNG_BYTES_DEFAULT
#define YOUNG_BYTES_DEFAULT (4ull * 1024ull * 1024ull)
#endif
/* YOUNG_BYTES_START: the first young budget, below the default; the start
 * phase ends when the program shows it needs the default
 * (young_start_size, gc_young_start_large, a hold that spends it). A
 * small program that allocates touched the whole default budget once it
 * had allocated that much, and the budget was its memory floor: at 1 MiB
 * fourteen of the LangArena programs read half their peak memory
 * (Brainfuck::Recursion 6.4 -> 3.4 MB, Distance::Jaro 6.7 -> 3.4,
 * Base64::Decode 7.8 -> 4.7). START_PROM_BYTES: the promotion that ends
 * the phase. */
#ifndef YOUNG_BYTES_START
#define YOUNG_BYTES_START (256ull * 1024ull)
#endif
#ifndef START_PROM_BYTES
#define START_PROM_BYTES (1ull * 1024ull * 1024ull)
#endif
/* START_PROM_SMALL_BYTES: the small objects' promotion that ends it. At
 * 1 MiB objects that outlive two collections and then die are promoted
 * sooner, and with no full collection after the phase they stay: a
 * churn of holders gaining children each round (tests/fixtures/heap/
 * churn.av) promoted 1.1 MB of them and read 10.6 MB against 6.8 at the
 * default start; ending at 128 KB of small objects, 7.3 MB. Of the
 * LangArena programs it moves Compress::LZWEncode's phase (11 young
 * collections fewer) and one of Json::ParseDom-Pure's collections. */
#ifndef START_PROM_SMALL_BYTES
#define START_PROM_SMALL_BYTES (128ull * 1024ull)
#endif
/* S_LARGE_AGE: the young
 * collections a young large object lives through before it is promoted.
 * 2 keeps a reached one young at its first survival (SURVIVED) and
 * promotes it at its second, with the remembered set kept for its holders
 * (gc_rem_keep_young_holders); 1 promotes it at its first survival (the
 * first rule). A fixed AVANT_YOUNG_MB promotes at once either way. Measured
 * 2 without small-object aging: the array header that owns a buffer was
 * promoted in place at the buffer's first survival and, remembered, kept
 * the buffer alive through its second (Sort::Quick 20 -> 23 MB), so 1 was
 * kept. With YOUNG_AGE 2 and holder aging (splus_age_holders) the header
 * stays young and dies with its buffer: 2 by measurement
 * (Sort::Quick / Merge / Self 19 / 20 / 21 ->
 * 11 / 13 / 14 MB RSS, Template::Regex / Parse 43 / 42 -> 37 / 36 MB). */
#ifndef S_LARGE_AGE
#define S_LARGE_AGE 2
#endif
/* LARGE_AGE_BYTES: with S_LARGE_AGE 2, a reached
 * young large object is promoted at its second survival only once at
 * least this many young bytes were allocated since its birth (the young
 * clock, gc_heap.young_clock); until then it stays young. Its age no
 * longer depends on the budget: at 4 MiB the second survival came after
 * 4-8 MiB of allocation, at the old 8 MiB after 8-16, and
 * Template::Regex / Parse promoted 17.4 MB of buffers instead of 7.0
 * (42 / 41 MB RSS against 37 / 36). A young large object that survived
 * is not counted in the young budget after the collection (counted, the
 * survivors filled a 4 MiB budget, the clock barely moved between
 * collections, and Template ran 18,395 young collections). Measured
 * 8 MiB gives Template 36 / 36 MB, Sort::Quick
 * 13 -> 11 MB, 16 MiB the same within 1 MB; 0 is the earlier rule. */
#ifndef LARGE_AGE_BYTES
#define LARGE_AGE_BYTES (8ull * 1024ull * 1024ull)
#endif
/* YOUNG_AGE (E's aging, kept inside S+'s
 * copy path): the young collections a small object S+ copies lives
 * through before it is promoted. 2 is one aging step: a survivor S+
 * copies out of an evacuated block at its first survival goes into a
 * survivor block (SPLUS_SURV during the collection), still young
 * (YOUNG | SURVIVED), and is promoted at its next survival (copied to
 * mature space, or in place); so the header that owns a short-lived
 * buffer dies young with it. 1 promotes every survivor at its first
 * survival (the first S+). A survivor S+ keeps in place (a kept block, a
 * block with mature lines, a shared program) is promoted at once either
 * way (S's rule), and a fixed AVANT_YOUNG_MB tenures at once. */
#ifndef YOUNG_AGE
#define YOUNG_AGE 2
#endif
/* The full-collection trigger: mature
 * growth since the last full collection reaching
 * max(FULL_TRIGGER_MIN, (HEAP_FACTOR - 1) * scanned live after it
 * + plain large live after it / PLAIN_LARGE_DIV), uncapped. A plain large
 * object (a large Bytes buffer: numbers or text, no reference in it) costs
 * a full collection one header to mark and one run to sweep, whatever its
 * size, so its bytes earn the growth allowance at 1/PLAIN_LARGE_DIV of the
 * rate of the bytes the mark reads. Counted whole, a program whose live
 * set is such buffers let as much dead buffer memory as it held live
 * pile up between full collections: per-run matrices and grids promoted
 * by their age and dying old (Matmul's 900 rows of 7.2 KB a matrix,
 * 65 -> 43 MB; Maze::AStar 206 -> 129 MB; at the same instruction counts
 * on every LangArena program). 8 by measurement on those rows (4, 8, 16
 * and no allowance at all): 4 kept 7-15% more of their peak than 8; 16
 * gave Maze::AStar 6% less memory for twice its full collections (45
 * against 23), and no allowance the same as 16. */
#ifndef PLAIN_LARGE_DIV
#define PLAIN_LARGE_DIV 8
#endif
#define FULL_TRIGGER_MIN (2ull * 1024ull * 1024ull)
#define HEAP_FACTOR_NUM 3
#define HEAP_FACTOR_DEN 2
/* The full collection due by allocation (gc_maybe_collect): at a young
 * collection the budget asks for, once the bytes allocated since the last
 * full collection (or complete one) pass max(ALLOC_FULL_MIN,
 * ALLOC_FULL_PCT percent of the heap after it: mature blocks and large
 * objects) in a program that has run a full collection, while the
 * mature growth since it has passed
 * ALLOC_FULL_GROWN_PCT percent of the full trigger and has stopped (it
 * grew by at most the budget / ALLOC_FULL_QUIET_DIV since the last budget
 * collection), a full collection runs in place of the young one, and
 * leaves the young generation young (gc_collect, keep_full). The
 * mature-growth trigger alone waits for growth a program that stopped
 * promoting never makes: what it promoted since the last full collection,
 * dead since, stayed to its exit (Compress::LZWEncode 12.1 -> 10.9 MB,
 * BWTEncode-Pure 16.4 -> 14.7, BWTEncode-Common 19.2 -> 17.9). Each
 * condition is measured:
 * - without the growth test every program that allocates ran full
 *   collections, and a full collection mid-run makes old what is live
 *   then (Json::ParseMapping's per-run 8.5 MB buffer, 24 -> 49 MB;
 *   Binarytrees::Arena's 25 MB arena, 30 -> 55 MB);
 * - a full collection that promotes what it marks gave LZWEncode +4%
 *   instructions and 12.1 MB: the per-run buffers it marks die old;
 * - without the stop test a program still promoting ran it before its
 *   growth trigger, and the young objects it left young were promoted by
 *   copies after it (Calculator::Interpreter +216 KB, 5.4 MB more
 *   promoted; Json::Generate +256 KB); at an eighth of the budget
 *   Calculator::Interpreter does not run it;
 * - before a program's first full collection, what young collections
 *   promoted was live when it ran (Json::Generate: 4.15 MB live of 4.16 MB
 *   promoted), and its first full collection cost 256 KB of resident
 *   memory; after the first one only (at half the trigger), LZWEncode
 *   keeps 12.1 -> 10.3 MB of
 *   its 9.8, BWTEncode-Pure 16.4 -> 14.7 of 13.9, BWTEncode-Common
 *   19.2 -> 17.7 of 15.0;
 * - the growth test at half the trigger ran it once in the compiler's
 *   own build, whose peak then rose 571 -> 616 MB (+0.7% instructions):
 *   the young sizing's path moved it to its larger mode (395 or 494 MB of
 *   heap, measured across young-budget settings too); at 60 and 65
 *   percent it reads 553 MB, at 75 571 MB; 65 by measurement, LZWEncode
 *   12.1 -> 10.9 MB (10.3 at half, 11.4 at 75);
 * - 100 percent and a 16 MiB floor gave Graph::BFS / AStar +15-17% (a
 *   steady 60 MB live set traced again for nothing); 200 percent with a
 *   16 or a 32 MiB floor the same gains without it; 400 percent and
 *   64 MiB half the LZWEncode gain. */
#ifndef ALLOC_FULL_PCT
#define ALLOC_FULL_PCT 200
#endif
#ifndef ALLOC_FULL_MIN
#define ALLOC_FULL_MIN (32ull * 1024ull * 1024ull)
#endif
#ifndef ALLOC_FULL_GROWN_PCT
#define ALLOC_FULL_GROWN_PCT 65
#endif
/* FULL_KEEP_LARGE: an ordinary full collection the growth trigger asks
 * for leaves the young large objects without references
 * (AVANT_TYPE_BYTES: buffers) young, with their age, and remembers their
 * holders; the small young objects it promotes as before. 0 promotes the buffers with everything it marks.
 * A full collection lands where the program is, and a buffer of a run in
 * progress it promoted died old and stayed to the next full collection:
 * at a 1 MiB young start Json::ParseMapping's one full collection fell
 * inside its first run and kept that run's 8.5 MB buffer to the exit
 * (24 -> 35 MB; left young, 22 MB). Buffers only: one without references
 * names no old object, so the proof and the remembered set's other
 * entries stay as they are. A kept buffer's later promotion is not
 * mature growth (LARGE_STAMP_SEEN): counted, Template::Parse ran 31 full
 * collections for 1 (+4% instructions). */
#ifndef FULL_KEEP_LARGE
#define FULL_KEEP_LARGE 1
#endif
/* FULL_KEEP_LARGE_MIN: the smallest buffer it leaves young. A smaller one
 * that then dies young frees a run the next large objects seldom fit,
 * and the program's peak grew by more than the buffer: Calculator::
 * Interpreter and Compress::BWTEncode-Common +250 KB each with every
 * buffer kept, their peak without the rule at 1 MiB (Json::ParseMapping's
 * 8.5 MB buffer is kept either way). */
#ifndef FULL_KEEP_LARGE_MIN
#define FULL_KEEP_LARGE_MIN (1ull * 1024ull * 1024ull)
#endif
/* A young large object's birth stamp (the word before its header, on
 * the young clock) with this bit set: a full collection found it live
 * and left it young (keep_large), and counted it in the live bytes its
 * trigger is made from, so its promotion is not mature growth again. */
#define LARGE_STAMP_SEEN (1ull << 63)
/* LARGE_RETURN_AGE: the return first gives back the large-object pages
 * that stayed free for this many ticks of its clock, in any chunk; then
 * the free memory of idle chunks, as before. A chunk where a run was
 * freed since the last tick was passed over whole, so long-free pages
 * beside a buffer freed and reused every cycle stayed resident
 * (Template::Parse 31.7 -> 29.3 MB, Template::Regex 32.4 -> 30.0). 4
 * ticks: memory a cycle takes back within them stays resident. 0 turns
 * it off. */
#ifndef LARGE_RETURN_AGE
#define LARGE_RETURN_AGE 4
#endif
/* LARGE_RESIDENT_FIT: a large object goes first where its pages are all
 * resident (free and dirty), then first fit as before: a buffer placed on
 * fresh pages beside a resident hole it fit grew the peak by its size
 * (Compress::BWTEncode-Common 17.9 -> 16.3 MB, BWTDecode-Pure 58.0 ->
 * 56.2). */
#ifndef LARGE_RESIDENT_FIT
#define LARGE_RESIDENT_FIT 1
#endif
#ifndef ALLOC_FULL_QUIET_DIV
#define ALLOC_FULL_QUIET_DIV 8
#endif
/* The policy's settings in a development build. A runtime compiled with
 * -DAVANT_GC_TUNE (CC="clang -DAVANT_GC_TUNE" sh runtime/build.sh) reads
 * the young sizing rule, the start budget, the ages, the hole rule and the
 * full trigger from AVANT_GC_TUNE_* variables (gc_tune_read,
 * avant_gc_collect.c, lists them), so one build serves a sweep of the
 * policy; a release build has no such variable and no such read: TUNE(F,
 * C) is the constant C there, and the code each setting adds is compiled
 * only under the macro. The defaults are the constants, so a development
 * build with no variable set makes the release build's decisions. */
#ifdef AVANT_GC_TUNE
typedef struct GcTune {
  uint64_t start;     /* AVANT_GC_TUNE_START_KB: the first budget */
  uint64_t dflt;      /* AVANT_GC_TUNE_DEFAULT_KB: YOUNG_BYTES_DEFAULT */
  uint64_t cap;       /* AVANT_GC_TUNE_CAP_KB: YOUNG_BYTES_CAP */
  uint64_t small_cap; /* AVANT_GC_TUNE_SMALL_CAP_KB: YOUNG_SMALL_CAP (0: none) */
  uint64_t big_pct;   /* AVANT_GC_TUNE_BIG_PCT: YOUNG_BIG_DEAD_PCT */
  uint64_t heap_div;  /* AVANT_GC_TUNE_HEAP_DIV: YOUNG_HEAP_DIV */
  uint64_t high_pct;  /* AVANT_GC_TUNE_HIGH_PCT: the survival that grows the budget, YOUNG_GROW_PCT */
  uint64_t low_pct;   /* AVANT_GC_TUNE_LOW_PCT: a low-survival collection, 10 */
  uint64_t streak;    /* AVANT_GC_TUNE_STREAK: high collections in a row to grow, 2 */
  uint64_t grow_pct;  /* AVANT_GC_TUNE_GROW_PCT: the growth step, 200 (doubling) */
  uint64_t shrink_pct; /* AVANT_GC_TUNE_SHRINK_PCT: the shrink step, 50 (halving) */
  uint64_t smooth;    /* AVANT_GC_TUNE_SMOOTH: 0 or 1 none, K: survival averaged with weight 1/K */
  uint64_t large_age; /* AVANT_GC_TUNE_LARGE_AGE_KB: LARGE_AGE_BYTES */
  uint64_t byte_age;  /* AVANT_GC_TUNE_BYTE_AGE_KB: 0 none, else a survivor block younger ages again in place */
  uint64_t no_holes;  /* AVANT_GC_TUNE_NO_HOLES: 0, 1 small objects, 2 small and medium */
  uint64_t ret;       /* AVANT_GC_TUNE_RETURN: 1 a chunk is decommitted only when the total stays at the target */
  uint64_t keep_full; /* AVANT_GC_TUNE_KEEP_FULL: 1 a triggered full collection leaves young objects young, 2 one due by allocation (the release rule), 3 both, 0 none */
  uint64_t plain_div; /* AVANT_GC_TUNE_PLAIN_DIV: PLAIN_LARGE_DIV */
  uint64_t full_pct;  /* AVANT_GC_TUNE_FULL_PCT: (HEAP_FACTOR - 1) * 100 */
  uint64_t mixed_age; /* AVANT_GC_TUNE_MIXED_AGE: N, young survivors filling at most N lines of a block with mature lines age in place (with MIXED_EVAC=0) */
  uint64_t trace;     /* AVANT_GC_TUNE_TRACE: 1 a line a collection on stderr */
  uint64_t retain_young; /* AVANT_GC_TUNE_RETAIN_YOUNG: 0 a young collection's return keeps no young cycle's use (YOUNG_RETAIN) */
  uint64_t mixed_evac; /* AVANT_GC_TUNE_MIXED_EVAC: N, a young collection evacuates a block with mature lines whose survivors fill at most N lines (MIXED_EVAC_LINES; 0 none) */
  uint64_t alloc_pct; /* AVANT_GC_TUNE_ALLOC_PCT: ALLOC_FULL_PCT (0 no full collection due by allocation) */
  uint64_t alloc_min; /* AVANT_GC_TUNE_ALLOC_MIN_KB: ALLOC_FULL_MIN */
  uint64_t alloc_base; /* AVANT_GC_TUNE_ALLOC_BASE: 0 the heap after the last full collection (mature blocks and large objects), 1 its live bytes */
  uint64_t alloc_grown; /* AVANT_GC_TUNE_ALLOC_GROWN_PCT: ALLOC_FULL_GROWN_PCT (0 any growth) */
  uint64_t start_prom; /* AVANT_GC_TUNE_START_PROM_KB: the start phase ends once young collections promoted this many bytes (0 never) */
  uint64_t alloc_quiet; /* AVANT_GC_TUNE_ALLOC_QUIET_DIV: ALLOC_FULL_QUIET_DIV (0 any growth) */
  uint64_t alloc_after; /* AVANT_GC_TUNE_ALLOC_AFTER: 1 (the release rule) no full collection is due by allocation before the program's first full collection, 0 also before it */
  uint64_t start_prom_small; /* AVANT_GC_TUNE_START_PROM_SMALL_KB: START_PROM_SMALL_BYTES (0 never) */
  uint64_t start_large; /* AVANT_GC_TUNE_START_LARGE: 1 the start phase ends once the young large objects a collection leaves pass the budget */
  uint64_t keep_large; /* AVANT_GC_TUNE_KEEP_LARGE: FULL_KEEP_LARGE (0 a full collection promotes young buffers too) */
  uint64_t ret_age;  /* AVANT_GC_TUNE_RET_AGE: LARGE_RETURN_AGE */
  uint64_t resident_fit; /* AVANT_GC_TUNE_RESIDENT_FIT: LARGE_RESIDENT_FIT */
  uint64_t keep_large_min; /* AVANT_GC_TUNE_KEEP_LARGE_MIN_KB: FULL_KEEP_LARGE_MIN */
  /* State. */
  uint64_t rate;      /* the smoothed survival, in millionths */
  uint64_t highs;     /* high-survival budget collections in a row */
  uint64_t *stamp;    /* byte_age: per block, the young clock when it became a survivor block */
  uint64_t stamp_n;
} GcTune;
extern GcTune gc_tune;
#define TUNE(f, c) (gc_tune.f)
void gc_tune_stamp(const void *block_base, uint64_t v);
uint64_t gc_tune_stamp_of(const void *block_base);
#else
#define TUNE(f, c) (c)
#endif
#define MAX_TYPES 65535
#define CACHE_BLOCKS 2
/* The defragmenter's least gain (avant_gc_defrag.c): an evacuation must free,
 * net, at least one block
 * for every DEFRAG_GAIN_DIV blocks' worth of live mature lines (and at
 * least one), because its fix-up walks every live object. 64 by
 * measurement (128 before), on the
 * fix-up's current shape: 4, 8, 16, 32, 64, 128, 256, 512 and the
 * one-block rule alone, on the collector benchmark's scenarios, bench/mature_defrag.av,
 * the suite's two fixtures that evacuate (with the nursery on and off),
 * the statistics set and LangArena's 50 tasks. 16, 32 and 64 gave the
 * same counts everywhere. Against them 128 ran one more evacuation in
 * heap/full_default.av (five against four, 4,272 more bytes moved for
 * the same 49 blocks freed: 0.03% more instructions, a peak_heap 20 KiB
 * higher) and was equal on everything else; 256, 512 and the one-block rule added an
 * evacuation to scenario 6 (5,424 bytes moved for one block beside an
 * 8 MiB live list: 3.6% more instructions, the same peak_heap); 8 began
 * to leave fragmentation (heap/full_default.av's peak_heap +0.8%) and 4
 * left most of it (its peak_heap with the nursery off 21.1 MB against
 * 14.2 MB). 64 is the largest of the three equal values: the farthest
 * from where memory is lost. LangArena's counts and peak_heap did not
 * move with any value. */
#ifndef DEFRAG_GAIN_DIV
#define DEFRAG_GAIN_DIV 64
#endif
#define GC_THREAD_ROOTS 8

/* SCALAR_LOS_MIN: numeric (type-0) buffers at or above this size are
 * young large objects. They do not move, so a parallel loop can keep
 * the address in a register, and a young collection still frees them
 * when unmarked. 900 doubles is 7200 bytes: under LOS_LIMIT, but large
 * enough that copying the row is the slow path. */

/* The spaces (gc_heap.space). Every block belongs to mature space; young
 * objects lie in free lines of mature blocks (the YOUNG flag says which).
 * SPACE_NURSERY is the young allocator's cursor only (its list stays
 * empty). E's from-space and to-space (SPACE_FROM, SPACE_TO) went with
 * E. */

#define SPACE_MATURE 0
#define SPACE_NURSERY 1
#define SPACE_COUNT 2

/* The heap. One reserved
 * address range (gc_heap_reserve, avant_gc_heap.c) of 4 MiB chunks,
 * each 128 blocks of 32 KiB, each 128 lines of 256 bytes. Every
 * per-block and per-line datum lives in a contiguous side table indexed
 * by the block's number (offset from gc_heap.base >> BLOCK_SHIFT): the
 * block records (gc_heap.blocks, one Block of 64 bytes each), the line marks
 * (gc_heap.lines, one byte per line) and the object-start bits (gc_heap.starts, one
 * bit per 8-byte granule, 512 bytes per block). The chunk map
 * (gc_heap.chunks) has one GcChunk per chunk. Everything is reserved
 * PROT_NONE and committed chunk by chunk, data and the side tables'
 * slices together, so [gc_heap.base, gc_heap.base + gc_heap.committed) is
 * exactly the committed chunks and one compare says whether an address
 * can be in a block. No block descriptor is allocated, no block hash
 * exists, and a lookup is address arithmetic.
 *
 * A block record is the runtime's alone: the inline allocation path in
 * generated code used to store
 * its new cursor at offset 32 of the record (bump); now the runtime
 * copies the thread's cursor there when it needs it (gc_alloc_sync,
 * gc_tl_settle: every slow allocation, every collection), so bump is the
 * allocation frontier of the block's last hole whenever the runtime
 * reads it.
 * line_mark and start point at the block's slices of gc_heap.lines and
 * gc_heap.starts (set when its chunk is committed; never changed), so code
 * indexes them as before. in_use is 1 while the block belongs to a
 * space; a free or cached block is not a heap block for any lookup. */
typedef struct Block {
  struct Block *next;  /* 0: the space's list, or the free list */
  uint8_t *base;       /* 8: the block's first byte (fixed) */
  uint8_t *line_mark;  /* 16: LINES_PER_BLOCK bytes in gc_heap.lines */
  uint8_t space;       /* 24 */
  uint8_t in_use;      /* 25 */
  uint16_t search;     /* 26: the hole search cursor, in lines; of a
                        * young block during a young collection: the
                        * lines that collection made live in it */
  uint8_t clean;       /* 28: free and madvised: zero, not resident */
  uint8_t kept;        /* 29: a young block's state in a young
                        * collection (SPLUS_*, YOUNG_EMPTY) */
  uint8_t young_lo;    /* 30: S: the lines young allocation used in this */
  uint8_t young_hi;    /* 31: block since the last collection, [lo, hi);
                        * hi 0: the block is not a young block (S) */
  uint8_t *bump;       /* 32: the cursor, as of the thread's last sync */
  uint8_t *limit;      /* 40 */
  uint64_t *start;     /* 48: START_WORDS words in gc_heap.starts */
  uint64_t idle;       /* 56: free: the return clock when freed; a young
                        * block in a young collection: its survivor
                        * bytes (S+) */
} Block;

_Static_assert(sizeof(Block) == 64, "a block record is 64 bytes");

/* One chunk's entry in the chunk map. kind:
 *   CHUNK_FREE       in no use (never committed past the high-water
 *                    mark; below it, given back: its data may be dirty)
 *   CHUNK_SMALL      128 blocks of small objects; used counts the blocks
 *                    taken (in a space or in the two-block cache)
 *   CHUNK_LARGE      large objects on exact runs of 4 KiB pages: alloc
 *                    is the free-page bitmap's complement (a set bit is
 *                    an allocated page), used counts allocated pages,
 *                    dirty_pages the pages that may hold non-zero bytes
 *   CHUNK_HUGE       the first chunk of one object larger than a chunk
 *                    holds; head is the run's length in chunks
 *   CHUNK_HUGE_CONT  a later chunk of that run; head is the first's index
 * dirty (FREE): the data was used and may hold non-zero bytes.
 * decommitted (FREE): the data is PROT_NONE (gc_heap_return).
 * free, nfree (SMALL): the chunk's free blocks, so a chunk whose
 * blocks are all free can be decommitted. nres (SMALL): how many of them
 * are resident (not madvised: Block.clean 0), kept where
 * gc_heap.free_resident is, so gc_heap_return reads a chunk's resident
 * free bytes without walking its free list.
 * idle: the full-collection count when the chunk last became free or
 * empty, or (LARGE) last freed a page; gc_heap_return returns only
 * memory idle since before the collection running it. */
#define CHUNK_FREE 0
#define CHUNK_SMALL 1
#define CHUNK_LARGE 2
#define CHUNK_HUGE 3
#define CHUNK_HUGE_CONT 4
typedef struct GcChunk {
  uint8_t kind;
  uint8_t dirty;
  uint16_t used;
  uint32_t head;
  struct Block *free;
  uint16_t nfree;
  uint8_t decommitted;
  uint8_t nres;
  uint32_t idle;
  uint64_t alloc[PAGE_WORDS];
  uint64_t dirty_pages[PAGE_WORDS];
  /* A large-object chunk's pages: the return clock's low byte when each
   * was last freed (gc_heap_return, LARGE_RETURN_AGE). */
  uint8_t freed_at[PAGES_PER_CHUNK];
} GcChunk;

/* One space's state, indexed
 * by SPACE_* in gc_heap.space (SPACE_COUNT of them):
 *   list   the space's blocks (avant_gc_heap.c owns the lists). The
 *          mature space's are two stacks and a direction: list and back,
 *          linked by Block.next,
 *          and rev. The space's blocks in order are list from its top
 *          down and then back from its bottom up; with rev set, back
 *          from its top down and then list from its bottom up (the same
 *          sequence read backwards). A new block goes to the head of the
 *          order (gc_new_block: the top of list, or of back with rev
 *          set), so the blocks taken since a collection began are at the
 *          tops of the two stacks, and reversing the order is flipping
 *          rev. A young collection unlinks the young blocks its sweep
 *          emptied from those tops and reverses the order
 *          (mature_drop_empty, avant_gc_sticky.c): what gc_filter_blocks
 *          did by walking, and reversing, every block of the heap.
 *          gc_mature_normalize puts the whole order into list (back
 *          empty, rev clear) for the code that walks it in order: a full
 *          collection, and mature allocation looking for a hole.
 *          EACH_MATURE_BLOCK visits every block in no stated order.
 *   cur    the space's bump cursor (avant_gc_alloc.c). A full block used
 *          to send the next allocation back through every older block
 *          (take_from_list + find_hole); workers allocate in mature
 *          space, and that walk dominated Matmul::T16.
 *   fresh  the cursor is a new block: when it fills, allocate another
 *          instead of rescanning full blocks. A full collection clears
 *          the cursor so the next allocation reuses holes.
 *   bytes  the block bytes of the space, kept as blocks enter a space,
 *          move between spaces and leave, so gc_note_peak reads
 *          them instead of walking every list. */
typedef struct GcSpace {
  struct Block *list;
  struct Block *cur;
  uint8_t fresh;
  uint8_t rev;
  uint64_t bytes;
  struct Block *back;
} GcSpace;

/* Every block of the mature space as `Block *B`, in no stated order (the
 * two stacks, GcSpace's comment). BODY must not unlink a block. */
#define EACH_MATURE_BLOCK(B, BODY)                                                  \
  do {                                                                              \
    int emb_k_;                                                                     \
    for (emb_k_ = 0; emb_k_ < 2; emb_k_++) {                                        \
      Block *B;                                                                     \
      for (B = emb_k_ ? gc_heap.space[SPACE_MATURE].back : gc_heap.space[SPACE_MATURE].list; B; B = B->next) { \
        BODY                                                                        \
      }                                                                             \
    }                                                                               \
  } while (0)

/* A walk over every large object (gc_large_next, avant_gc_los.c), in
 * address order. The walk may free the object it just returned. */
typedef struct LargeIter {
  uint64_t c;
  uint32_t p;
} LargeIter;

/* A frame on a thread's chain (avant_gc_top): generated code's frames
 * (avant_gc_enter) and runtime C's handle scopes (AVANT_GC_SCOPE, RC1)
 * alike; the type is avant_gc.h's AvantGcFrame. */
typedef AvantGcFrame Frame;

/* The one frame-slot iterator. Every root walker reads frame records through
 * the three macros below and nothing else, so the record's layouts are
 * known in one place: how a record names the one before it (prev), and
 * which words are its root slots, as the slot's address (a local of
 * generated code, a C local a scope or a user frame registered). Two
 * layouts (avant_gc.h): a record generated code links holds its slot
 * locals in place after { prev, desc }, and desc maps their root words
 * (inline, or through an AvantGcFrameMap); every other record (user C's,
 * a scope's, a frame of a compiler built before the in-place layout) has
 * a slot array, slots[0..n).
 *
 *   EACH_FRAME(HEAD, F, BODY)        the records of a chain from its
 *                                    innermost one HEAD, innermost first,
 *                                    as `Frame *F`; BODY may `break` out
 *                                    of the walk
 *   EACH_SLOT_OF(F, SLOT, BODY)      the root slots of record F as
 *                                    `void **SLOT`: SLOT is the slot's
 *                                    address, *SLOT the reference it holds
 *   EACH_FRAME_SLOT(HEAD, SLOT, BODY) every slot of every record of the
 *                                    chain; BODY must not use break or
 *                                    continue
 *
 * gc_thread_frames(T) is a registered thread's chain head; the collecting
 * thread's own is avant_gc_top. The walkers: the young trace and its
 * fix-up (avant_gc_sticky.c), the full mark (avant_gc_mark.c), the
 * defragmenter's fix-up (avant_gc_defrag.c), the verifier's root walks
 * (avant_gc_verify.c: verify_each_root, the stale-root checks of the
 * whole and the incremental sticky check, the defragmentation check),
 * the proof's root walk (avant_gc_proof.c), the stalled-handshake report
 * (avant_gc_safepoint.c, records only) and the "is it rooted" test of a
 * growth's freed buffer (avant_gc_los.c). avant_gc_root and
 * avant_gc_root_begin (avant_gc_roots.c) fill a user frame's slot array;
 * they register slots, they do not walk roots. */
#define EACH_FRAME(HEAD, F, BODY)                                                   \
  do {                                                                              \
    Frame *F;                                                                       \
    for (F = (HEAD); F; F = F->prev) {                                              \
      BODY                                                                          \
    }                                                                               \
  } while (0)

/* Whether a record holds its root words in place (generated code's), and
 * its desc. These helpers and gc_thread_frames are always in line, so the
 * stalled-handshake report, which reads a running thread's chain on
 * purpose and is not instrumented by ThreadSanitizer, reads it with no
 * instrumented call of its own. */
static inline __attribute__((always_inline)) uintptr_t gc_frame_desc(const Frame *f) {
  return (uintptr_t)f->slots;
}

static inline __attribute__((always_inline)) int gc_frame_inplace(const Frame *f) {
  return (gc_frame_desc(f) & (AVANT_GC_FRAME_INPLACE | AVANT_GC_FRAME_MAPPED)) != 0;
}

/* The words after an in-place record's two header words. */
static inline void **gc_frame_words(const Frame *f) {
  return (void **)((uintptr_t)f + 2 * sizeof(void *));
}

/* EACH_SLOT_OF: an in-place record with an inline map walks its map's
 * bits (the common record, a loop the compiler keeps in registers);
 * any other record walks n entries, a map's word indices or a slot
 * array's slot addresses (an entry of the array is passed on as it is,
 * null included). BODY appears twice in the expansion; `break` and
 * `continue` act on the slot loop in both. */
#define EACH_SLOT_OF(F, SLOT, BODY)                                                 \
  do {                                                                              \
    const Frame *eso_f_ = (F);                                                      \
    uintptr_t eso_d_ = gc_frame_desc(eso_f_);                                       \
    if (eso_d_ & AVANT_GC_FRAME_INPLACE) {                                          \
      void **eso_w_ = gc_frame_words(eso_f_);                                       \
      uint64_t eso_b_;                                                              \
      for (eso_b_ = (uint64_t)eso_d_ >> 1; eso_b_; eso_b_ &= eso_b_ - 1) {          \
        void **SLOT = eso_w_ + __builtin_ctzll(eso_b_);                             \
        BODY                                                                        \
      }                                                                             \
    } else {                                                                        \
      const uint32_t *eso_x_ = NULL;                                                \
      void ***eso_s_ = eso_f_->slots;                                               \
      uint32_t eso_n_ = 0, eso_i_;                                                  \
      if (eso_d_ & AVANT_GC_FRAME_MAPPED) {                                         \
        const AvantGcFrameMap *eso_m_ = (const AvantGcFrameMap *)(eso_d_ - AVANT_GC_FRAME_MAPPED); \
        eso_x_ = eso_m_->word;                                                      \
        eso_n_ = (uint32_t)eso_m_->n;                                               \
      } else {                                                                      \
        eso_n_ = eso_f_->n;                                                         \
      }                                                                             \
      for (eso_i_ = 0; eso_i_ < eso_n_; eso_i_++) {                                 \
        void **SLOT = eso_x_ ? gc_frame_words(eso_f_) + eso_x_[eso_i_] : eso_s_[eso_i_]; \
        BODY                                                                        \
      }                                                                             \
    }                                                                               \
  } while (0)

#define EACH_FRAME_SLOT(HEAD, SLOT, BODY) EACH_FRAME(HEAD, efs_f_, { EACH_SLOT_OF(efs_f_, SLOT, BODY); })

/* A record's scope bits (AVANT_GC_SCOPE_OPEN, AVANT_GC_FRAME_C): none
 * for an in-place record, whose words after prev and desc are its
 * function's locals. */
static inline __attribute__((always_inline)) uint32_t gc_frame_scope(const Frame *f) {
  return gc_frame_inplace(f) ? 0u : f->scope;
}

/* A record generated code linked (not a runtime scope, not a user C
 * frame), and its slot count. */
static inline __attribute__((always_inline)) int gc_frame_generated(const Frame *f) {
  return (gc_frame_scope(f) & (AVANT_GC_SCOPE_OPEN | AVANT_GC_FRAME_C)) == 0;
}

static inline __attribute__((always_inline)) uint32_t gc_frame_slot_count(const Frame *f) {
  uintptr_t d = gc_frame_desc(f);
  if (d & AVANT_GC_FRAME_INPLACE) {
    return (uint32_t)__builtin_popcountll((uint64_t)d >> 1);
  }
  if (d & AVANT_GC_FRAME_MAPPED) {
    return (uint32_t)((const AvantGcFrameMap *)(d - AVANT_GC_FRAME_MAPPED))->n;
  }
  return f->n;
}

/* A registered thread's collector state as other threads see it
 * (the handshake). state is GC_RUNNING, GC_NATIVE or
 * GC_SAFEPOINT (avant_gc_safepoint.c); owner is the thread's GcThread,
 * whose runtime-held slots every collection visits. */
enum { GC_RUNNING = 0, GC_NATIVE = 1, GC_SAFEPOINT = 2 };
struct GcThread;
typedef struct ThreadReg {
  struct ThreadReg *next;
  Frame **head;
  void *stack_lo;
  void *stack_hi;
  atomic_int state;
  struct GcThread *owner;
  /* The kernel's thread id, for the verifier's stalled-handshake report. */
  int tid;
} ThreadReg;

/* A registered thread's frame chain, from its innermost record. */
static inline __attribute__((always_inline)) Frame *gc_thread_frames(const ThreadReg *t) {
  return t->head ? *t->head : NULL;
}

typedef struct PinEnt {
  struct PinEnt *next;
  void *payload;
  int count;
} PinEnt;

/* Type maps. An entry describes which payload words of
 * an object of that type id hold references: bit i of the bitmap
 * (chunk i / 64, bit i % 64) is payload word i. The bitmap has any
 * length (nchunks 64-bit chunks). stride == 0 describes one record:
 * words past the payload size are skipped. stride > 0 describes a
 * buffer of repeated elements of stride words each (an Array element
 * buffer of a by-value struct or union): the bitmap is one element's
 * and applies to every whole element in the payload. Every walker goes
 * through EACH_REF_SLOT or EACH_REF_SLOT_WALK, so they all read the same
 * description (EACH_REF_SLOT through the list made from it for a small
 * record, gc_heap.refs). */
typedef struct TypeMap {
  uint64_t *words;
  uint64_t first;
  uint32_t nchunks;
  uint32_t stride;
  uint32_t nrefs;
} TypeMap;

/* A sorted set of blocks: a defragmenting full collection's evacuated
 * blocks about to be freed. (Once also the mature blocks
 * the collecting thread's C stack named.) */
typedef struct BlockSet {
  Block **v;
  size_t n;
  size_t cap;
} BlockSet;

/* Visit every reference slot of payload P as `void **SLOT`, by the
 * type's bitmap (a pointer buffer: every word). BODY must not use break
 * or continue. The description itself: EACH_REF_SLOT below reads the
 * list made from it for small records and comes here for every other
 * object; AVANT_GC_VERIFY's checks (avant_gc_verify.c) always walk the
 * bitmap, so the verifier does not depend on the list. */
#define EACH_REF_SLOT_WALK(P, SLOT, BODY)                                           \
  do {                                                                              \
    void **ers_p_ = (void **)(P);                                                   \
    const AvantHeader *ers_h_ = avant_header(ers_p_);                               \
    uint32_t ers_id_ = ers_h_->type_id;                                             \
    size_t ers_nw_ = (size_t)ers_h_->size / sizeof(void *);                         \
    if (ers_id_ == AVANT_TYPE_PTRS) {                                               \
      size_t ers_i_;                                                                \
      for (ers_i_ = 0; ers_i_ < ers_nw_; ers_i_++) {                                \
        void **SLOT = ers_p_ + ers_i_;                                              \
        BODY                                                                        \
      }                                                                             \
    } else if (ers_id_ != AVANT_TYPE_BYTES && ers_id_ < MAX_TYPES &&                \
               gc_heap.type_set[ers_id_]) {                                               \
      const TypeMap *ers_m_ = &gc_heap.types[ers_id_];                                    \
      size_t ers_s_ = ers_m_->stride ? (size_t)ers_m_->stride : ers_nw_;            \
      size_t ers_ne_ = ers_m_->stride ? ers_nw_ / ers_s_ : 1;                       \
      size_t ers_e_;                                                                \
      for (ers_e_ = 0; ers_e_ < ers_ne_; ers_e_++) {                                \
        void **ers_b_ = ers_p_ + ers_e_ * ers_s_;                                   \
        uint32_t ers_c_;                                                            \
        for (ers_c_ = 0; ers_c_ < ers_m_->nchunks; ers_c_++) {                      \
          uint64_t ers_w_ = ers_m_->words[ers_c_];                                  \
          while (ers_w_) {                                                          \
            size_t ers_i_ = (size_t)ers_c_ * 64 + (size_t)__builtin_ctzll(ers_w_);  \
            ers_w_ &= ers_w_ - 1;                                                   \
            if (ers_i_ < ers_s_) {                                                  \
              void **SLOT = ers_b_ + ers_i_;                                        \
              BODY                                                                  \
            }                                                                       \
          }                                                                         \
        }                                                                           \
      }                                                                             \
    }                                                                               \
  } while (0)

/* A small record's reference words as a list: gc_heap.refs[type id], one
 * 64-bit word per type id. Its low
 * byte is the count of reference words, 0 to TYPE_REFS_MAX, and the bytes
 * after it are their payload word indexes in ascending order; or the low
 * byte is TYPE_REFS_WALK and the type is walked by its bitmap. A type is
 * "small" when it is one record (stride 0) with at most seven reference
 * words, all among its first 256 payload words: what one word holds, so
 * the walk of such an object is one load and a short loop instead of the
 * type id's two special cases, the type table, the stride test with its
 * division and the loop over bitmap chunks and bits (78 instructions for
 * a one-field object). A type with no map and
 * AVANT_TYPE_BYTES have count 0 (the table is zero until a map is
 * registered, and EACH_REF_SLOT_WALK visits nothing of them either);
 * AVANT_TYPE_PTRS, element buffers (stride > 0) and larger records are
 * TYPE_REFS_WALK. gc_type_refs_update (avant_gc_heap.c) makes an entry
 * whenever its type's map changes; gc_init_slow makes AVANT_TYPE_PTRS's.
 * The layout stays in the type, read through the id the header carries
 * (Valk keeps it in the block: one size and one layout per block; Avant
 * keeps headers). */
#define TYPE_REFS_MAX 7u
#define TYPE_REFS_WALK 0xffu
/* On a TYPE_REFS_WALK entry only (every reader of the list keys on the
 * low byte): bit 8 says a large object of the type is carded (gc_carded:
 * AVANT_TYPE_PTRS, and an element buffer, stride > 0, with a reference
 * word), and the high 32 bits are then the size of one element in bytes
 * (8 for a pointer buffer), the span the slot barrier marks
 * (avant_barrier_slot): one load of the word the trace reads anyway
 * answers both. */
#define TYPE_REFS_CARD 0x100u
#define TYPE_REFS_SPAN_SHIFT 32

/* Visit every reference slot of payload P as `void **SLOT`: a small
 * record's by its list, a word past the payload's size skipped as the
 * bitmap walk skips it; any other object's by EACH_REF_SLOT_WALK. BODY
 * must not use break or continue. */
#define EACH_REF_SLOT(P, SLOT, BODY)                                                \
  do {                                                                              \
    void **erl_p_ = (void **)(P);                                                   \
    const AvantHeader *erl_h_ = avant_header(erl_p_);                               \
    uint64_t erl_d_ = gc_heap.refs[erl_h_->type_id];                                \
    unsigned erl_n_ = (unsigned)(erl_d_ & 0xffu);                                   \
    if (erl_n_ <= TYPE_REFS_MAX) {                                                  \
      size_t erl_nw_ = (size_t)erl_h_->size / sizeof(void *);                       \
      for (; erl_n_; erl_n_--) {                                                    \
        erl_d_ >>= 8;                                                               \
        if ((size_t)(erl_d_ & 0xffu) < erl_nw_) {                                   \
          void **SLOT = erl_p_ + (size_t)(erl_d_ & 0xffu);                          \
          BODY                                                                      \
        }                                                                           \
      }                                                                             \
    } else {                                                                        \
      EACH_REF_SLOT_WALK(erl_p_, SLOT, BODY);                                       \
    }                                                                               \
  } while (0)

#define AVANT_FLAG_REM 16u
/* Card marking, runtime-internal like REM. A
 * carded object is a large buffer of references: a pointer buffer
 * (AVANT_TYPE_PTRS) or an element buffer of by-value structs or unions
 * with a reference word (LARGE and the type's TYPE_REFS_CARD,
 * gc_carded). A store into it marks the cards its element spans from
 * the slot (avant_barrier_slot) and a young collection scans only the
 * reference slots of its marked cards. The other objects keep object
 * remembering (REM), a hybrid of the two. (An element buffer was once
 * remembered whole: a 100,000-element Array of a struct holding a
 * String, filled under the full stress mode, had every element scanned
 * and fixed at each of its 300,000 young collections.)
 * REMC: a carded object is in the remembered set. It is not REM, so the
 * generated code's inline barrier test (HEAP and YOUNG or REM or CARD_ALL)
 * never skips a store into a mature carded object unless CARD_ALL is set:
 * every store while CARD_ALL is clear reaches the runtime with its slot.
 * CARD_ALL: every card counts as marked (a barrier that named the holder
 * only: avant_barrier, avant_barrier_at); set only after REMC and remset
 * insertion, and cleared whenever REMC is cleared (gc_rem_full_scrub,
 * rem_empty, gc_cards_settle). The next young collection scans the whole
 * object and then marks the cards exactly. CARD_SCAN: this young
 * collection scanned only its marked cards (cleared with MARKED,
 * gc_clear_noted). */
#define AVANT_FLAG_REMC 1024u
#define AVANT_FLAG_CARD_ALL 2048u
#define AVANT_FLAG_CARD_SCAN 4096u
/* The inline barrier tests read HEAP, YOUNG, REM and CARD_ALL as 0x8830
 * (the generated code's) and YOUNG and REM as 0x30 (avant_gc.h's
 * avant_barrier_slot_young). */
_Static_assert((AVANT_FLAG_HEAP | AVANT_FLAG_YOUNG | AVANT_FLAG_REM | AVANT_FLAG_CARD_ALL) == 0x8830u,
               "the inline barrier tests' mask");
/* (128, AVANT_FLAG_LOS_KEEP, the promotion at first survival of a young
 * large object a heap field reached, is retired:
 * an edge to a young large object is remembered like any young edge.) */

/* The verifier's visited bit (avant_gc_verify.c), internal to the
 * runtime like REM. FORWARDED was once the verifier's, until it became the
 * forwarding mark of the header (gc_set_forward). */
#define AVANT_FLAG_VSEEN 256u

/* A young collection's "promoted by this collection" bit (S+): set by
 * promote_young, cleared with MARKED by gc_clear_noted,
 * internal to the runtime like REM (128 was LOS_KEEP's, retired). S+'s holder
 * aging reads it (splus_age_holders). */
#define AVANT_FLAG_PROMOTED_NOW 128u

/* The proof's "logged since the last full collection" bit (GcProof
 * below), internal to the runtime like REM: set on
 * an object that is not young when the barrier's slow call logs the
 * references it holds, cleared when the next full collection begins (the
 * holders list). A header copied by the defragmenter never carries it
 * (the bits are cleared before anything moves). Generated code reads it
 * too: the inline pop of a reference takes no call for a logged buffer
 * (compiler/llvm/emit_gc.av ll_array_pop). */
#define AVANT_FLAG_LOGGED 512u

/* The collector's counters, per family. AvantGcStats (avant_rt.h, ABI:
 * avant_g_stats) keeps its seven; every other counter is a field of one family
 * here, written where its event happens and printed by its family's routine in
 * avant_gc_stats.c (AVANT_GC_STATS=1, one line at exit). */

/* root: root bookkeeping call counts: every call to
 * avant_gc_root (and every slot of avant_gc_root_begin), avant_gc_reload,
 * and avant_gc_enter, so a profile can split call volume from per-call
 * cost; avant_gc_frame_enter counts its frame and the frame's slots too
 * (the frames generated code links inline count nothing,
 * so in the inline forms these are the outermost frames). interiors counts the slots and root locations the young copy
 * found naming an object's interior rather than its start. */
typedef struct GcRootCounters {
  uint64_t interiors;
  uint64_t roots;
  uint64_t reloads;
  uint64_t enters;
} GcRootCounters;

/* A counter written while other threads run. Every thread counts the
 * root calls it makes in its own GcThread (root_ctr; roots, reloads and
 * enters, the calls of avant_gc_enter, avant_gc_frame_enter,
 * avant_gc_root, avant_gc_root_begin and avant_gc_reload, which take no
 * lock), so each count has one writer and is exact; a thread's counts
 * join gc_heap.ctr.root when it unregisters (gc_root_ctr_leave), and
 * the statistics read the sum of the global part and every registered
 * thread's (gc_root_ctr_sum), under the thread list's lock. The other
 * counters a mutator writes outside a collection (avant_g_stats's
 * allocated bytes and peak heap) are written under the world lock and
 * read by a thread that holds no lock (`gc.hold`'s base,
 * avant_gc_stats). Both kinds are read and written by relaxed atomic
 * accesses: one writer at a time, so a load and a store make an exact
 * increment (clang folds them into the one add to memory a plain `+=`
 * was), and a reader beside a writer reads a value the counter had,
 * where a plain read would be a data race by C's rules. */
static inline uint64_t gc_ctr_get(const uint64_t *c) {
  return __atomic_load_n(c, __ATOMIC_RELAXED);
}

static inline void gc_ctr_add(uint64_t *c, uint64_t n) {
  __atomic_store_n(c, __atomic_load_n(c, __ATOMIC_RELAXED) + n, __ATOMIC_RELAXED);
}

/* rem: remembered-set observability: scans counts
 * every remembered-set scan in gc_gen_young_copy (probe and real passes
 * alike), entries/fields sum the set size and field slots visited at each
 * scan, peak is the largest frontier seen at a scan start, adds counts
 * successful rem_add inserts, cleared counts frontier evictions. */
typedef struct GcRemCounters {
  uint64_t scans;
  uint64_t entries;
  uint64_t fields;
  uint64_t peak;
  uint64_t adds;
  uint64_t cleared;
} GcRemCounters;

/* def: mature defragmentation observability: per-block live-line histogram
 * built from the line marks a full
 * collection already makes. Buckets by live lines in a 128-line block:
 * 0, 1-32, 33-64, 65-96, 97-127, 128. Wasted bytes count only partly
 * live blocks ((128 - live) * LINE_SIZE); empty blocks are freed whole
 * by the existing sweep and are not fragmentation waste. The evac_*,
 * freed_blocks and skipped fields count the evacuation; stop_lines the
 * lines of a block whose evacuation stopped that only moved objects held
 * (freed then; printed only in a program that had one).
 * Counters are cumulative over full collections. */
typedef struct GcDefCounters {
  uint64_t blocks;
  uint64_t live_lines;
  uint64_t wasted;
  uint64_t hist[6];
  uint64_t evac_blocks;
  uint64_t evac_bytes;
  uint64_t freed_blocks;
  uint64_t skipped;
  uint64_t stop_lines;
} GcDefCounters;

/* srv, yng, pk: survival and peak-heap observability. srv: probes counts
 * adaptive survival probes, used/surv sum
 * the nursery bytes in use and the surviving bytes at each probe,
 * min/max are the extreme surviving-byte readings, and hist buckets the
 * surv/used ratio in percent (0, 1-10, 10-25, 25-50, 50-75, 75-100) so
 * phase oscillation is visible. The probe is retired: the family stays
 * in the statistics line,
 * always 0. */
typedef struct GcSrvCounters {
  uint64_t probes;
  uint64_t used;
  uint64_t surv;
  uint64_t min;
  uint64_t max;
  uint64_t hist[6];
} GcSrvCounters;

/* yng: min/max bound the adaptive young threshold over the run.
 * sticky counted the threshold's sticky growths (young_pause, retired:
 * always 0; ctr.size counts the adaptations).
 * (cpy_peak, E's from-space plus to-space bytes during one young copy,
 * went with E; the statistics line prints 0.) */
typedef struct GcYngCounters {
  uint64_t min;
  uint64_t max;
  uint64_t sticky;
} GcYngCounters;

/* pk: the heap composition (block bytes per space, large-object bytes,
 * cached block bytes) at the moment peak_heap was last set
 * (gc_note_peak). (pk_from and pk_to, E's spaces, print 0.) */
typedef struct GcPkCounters {
  uint64_t nursery;
  uint64_t mature;
  uint64_t large;
  uint64_t cache;
} GcPkCounters;

/* los: large-object observability: allocs
 * and alloc_bytes count every gc_los_alloc by chunk bytes (the heap
 * charge for a large object); callocs counts fresh calloc calls,
 * spare_hits counts exact-size spare reuses, spare_cached counts dead
 * young Bytes buffers kept into the single spare slot, spare_dropped
 * counts spares freed unused, and freed counts large objects returned to
 * free. scalar counts Bytes allocations that are large only through
 * SCALAR_LOS_MIN, big counts allocations large through LOS_LIMIT.
 * young/mature split the birth space. hist buckets payload bytes: under
 * 16 KiB, 16-64 KiB, 64-256 KiB, 256 KiB-1 MiB, 1-4 MiB, at least 4 MiB.
 * live samples the marked large bytes at the liveness decision of each
 * collection (gc_reclaim_young_large for young, gc_sweep_large for full):
 * sum over samples, peak the largest single sample. promoted counts young
 * large objects tenured by promote_young_large. trims and trim_bytes count
 * the large objects avant_gc_large_trim shrank in place and the run bytes
 * that went back; drops and drop_bytes the large
 * buffers a growth freed at once through avant_gc_large_drop, also
 * counted in freed. */
typedef struct GcLosCounters {
  uint64_t allocs;
  uint64_t alloc_bytes;
  uint64_t callocs;
  uint64_t spare_hits;
  uint64_t spare_cached;
  uint64_t spare_dropped;
  uint64_t freed;
  uint64_t scalar_allocs;
  uint64_t scalar_bytes;
  uint64_t big_allocs;
  uint64_t big_bytes;
  uint64_t young_allocs;
  uint64_t young_bytes;
  uint64_t mature_allocs;
  uint64_t mature_bytes;
  uint64_t hist[6];
  uint64_t live_sum;
  uint64_t live_peak;
  uint64_t live_samples;
  uint64_t promoted;
  uint64_t promoted_bytes;
  uint64_t trims;
  uint64_t trim_bytes;
  uint64_t drops;
  uint64_t drop_bytes;
} GcLosCounters;

/* pause, why, frag, prom: the pause, cause, fragmentation and promotion
 * statistics. pause: the wall time of every collection (CLOCK_MONOTONIC around
 * gc_collect's body), young and full summed in nanoseconds, and the
 * longest single pause. */
typedef struct GcPauseCounters {
  uint64_t young_ns;
  uint64_t full_ns;
  uint64_t max_ns;
  /* The handshake: collections that waited for at least
   * one other registered thread, the time spent waiting for the others to
   * reach a safepoint or native state (summed), and the longest wait. */
  uint64_t hs_n;
  uint64_t hs_ns;
  uint64_t hs_max_ns;
  /* Stress collections that kept the world lock, no other thread
   * running (gc_stop_world_held). */
  uint64_t hs_held;
} GcPauseCounters;

/* why: full collections by cause (GcWhy): mature space grew by the
 * trigger mostly through promotion (bytes the young collection moved or
 * promoted into mature space since the last full collection) or mostly
 * through mature allocation (allocation in mature space: worker threads,
 * the JSON pool, the nursery off); the heap limit
 * (AVANT_HEAP_MAX_MB, a refused block or page run, or a full collection
 * a no-GC region left pending); or an explicit request (avant_gc_collect, the
 * HTTP boundary's avant_gc_heap_goal_collect). */
typedef struct GcWhyCounters {
  uint64_t promotion;
  uint64_t mature;
  uint64_t limit;
  uint64_t heap_goal;
  uint64_t explicit_;
} GcWhyCounters;

/* frag: fragmentation, at each full collection after the mark (before
 * the sweep):
 * the free lines of the partly used blocks (some line live, some free)
 * of every space, and every block's lines. free_lines and lines are
 * summed over the full collections; weighted is the program's aggregate,
 * the free-line fraction weighted by the heap bytes (gc_heap.heap_bytes)
 * at each full collection, kept as the two sums (num in line-fraction
 * times bytes, den in bytes) so the line prints num / den in parts per
 * million; max_ppm is the largest single collection's fraction. */
typedef struct GcFragCounters {
  uint64_t fulls;
  uint64_t free_lines;
  uint64_t lines;
  double num;
  double den;
  uint64_t max_ppm;
} GcFragCounters;

/* prom: bytes promoted into mature space by young collections: copied
 * (a survivor copied into a mature block, S+) and large (a young large
 * object whose YOUNG is cleared); in place, sticky.inplace. (prom_pinned,
 * E's pinned nursery objects, printed 0 once E went and then left the
 * line: S+ promotes them in place like any survivor of a kept block.) */
typedef struct GcPromCounters {
  uint64_t copied;
  uint64_t large;
} GcPromCounters;

/* size: the young budget's adaptations (young_size in
 * avant_gc_collect.c): doublings and halvings. */
typedef struct GcSizeCounters {
  uint64_t grows;
  uint64_t shrinks;
} GcSizeCounters;

/* (keep, E's kept-in-place nursery objects and blocks,
 * went with E: the statistics line prints its three
 * fields as 0. S+ counts the blocks it keeps in place in
 * sticky.kept_blocks.) */

/* sticky (candidate S, the in-place young collection): inplace is the
 * bytes S's young collections promoted in place (block objects; young
 * large objects count in prom.large as for E); blocks the young blocks
 * swept, holes the holes the young allocator took (a fresh block is one
 * hole), freed_lines the lines of the young blocks' used ranges the
 * young sweeps found without a survivor, overflow the medium objects
 * placed in the overflow block because the current hole could not hold
 * them, returned the empty young blocks the young sweeps gave back to
 * their chunks; S+'s: evac_blocks the
 * young blocks evacuated, kept_blocks the young blocks kept in place
 * because a young object in them was named imprecisely, copy_blocks the
 * fresh blocks the copies went to (the bytes copied are prom.copied and
 * AvantGcStats.copied_bytes); aged the bytes copied into survivor blocks
 * still young (YOUNG_AGE 2; in copied_bytes, not in
 * prom.copied), surv_blocks the survivor blocks they went to,
 * aged_holders the holders of young large objects aged out of blocks S+
 * does not evacuate (splus_age_holders); aged_inplace_blocks the survivor
 * blocks whose dense aged survivors were promoted in place at their next
 * collection; dense_blocks the dense young blocks a
 * high-survival collection promoted in place instead of copying,
 * here_blocks the ones it aged where they lie and here_bytes their
 * survivors' bytes (SPLUS_DENSE_NUM's comment). */
typedef struct GcStickyCounters {
  uint64_t inplace;
  uint64_t blocks;
  uint64_t holes;
  uint64_t freed_lines;
  uint64_t overflow;
  uint64_t returned;
  uint64_t evac_blocks;
  uint64_t kept_blocks;
  uint64_t copy_blocks;
  uint64_t aged;
  uint64_t surv_blocks;
  uint64_t aged_holders;
  uint64_t aged_inplace_blocks;
  uint64_t dense_blocks;
  uint64_t here_blocks;
  uint64_t here_bytes;
  uint64_t retires;
  uint64_t retired;
  uint64_t probes;
  uint64_t keeps;
  uint64_t keep_fell;
  uint64_t keep_bytes;
  /* Ordinary full collections that left young buffers young
   * (FULL_KEEP_LARGE), and those buffers' bytes. */
  uint64_t large_keeps;
  uint64_t large_keep_bytes;
  /* The sticky full collections, the bytes they marked (what is not
   * old) and the logged holders they scanned. */
  uint64_t stickies;
  uint64_t sticky_bytes;
  uint64_t sticky_holders;
} GcStickyCounters;

/* proof: the complete collection (GcProof below). asked: the full
 * collections that asked the proof (every forced one, and every due
 * one); forced: the forced ones among them; held: the ones it held for,
 * which ran as young collections (idle: of them, the ones with nothing
 * young, which ran nothing); fell[W]: the ones that traced, because
 * of W (GcProofWhy: the first reason met; a proof that held on a heap
 * that is mostly young is among them, PROOF_YOUNG_HEAVY); logged and
 * refs: the holders and the reference words the barrier's slow call
 * logged; log_peak: the most words the log held at a check; roots: the
 * root referents saved at the last full collection. */
#define PROOF_WHYS 13
typedef struct GcProofCounters {
  uint64_t asked;
  uint64_t forced;
  uint64_t held;
  uint64_t idle;
  uint64_t fell[PROOF_WHYS];
  uint64_t logged;
  uint64_t refs;
  uint64_t log_peak;
  uint64_t roots;
} GcProofCounters;

typedef struct GcCounters {
  GcRootCounters root;
  GcRemCounters rem;
  GcDefCounters def;
  GcSrvCounters srv;
  GcYngCounters yng;
  GcPkCounters pk;
  GcLosCounters los;
  GcPauseCounters pause;
  GcWhyCounters why;
  GcFragCounters frag;
  GcPromCounters prom;
  GcSizeCounters size;
  GcStickyCounters sticky;
  GcProofCounters proof;
  /* The largest live byte count a collection measured. */
  uint64_t peak_live;
} GcCounters;

/* The settings: read from the
 * environment once, by gc_init_slow (gc_settings_read,
 * avant_gc_collect.c), and never changed after. The knobs, their values
 * and the parsing rule are documented in one place, avant_gc.h. */
typedef struct GcSettings {
  /* AVANT_YOUNG_MB in bytes; 0: the adaptive young threshold. */
  uint64_t young_fixed;
  /* AVANT_HEAP_MAX_MB in bytes; 0: no limit. */
  uint64_t heap_max;
  /* AVANT_HEAP_RESERVE_GB: the heap's address reservation, in GiB. */
  uint64_t reserve_gb;
  /* AVANT_NURSERY=0: no young generation, full non-moving collections
   * only. */
  int nursery_off;
  /* AVANT_GC_DEFRAG: mature evacuation in full collections
   * (avant_gc_defrag.c); off, the histogram stays on. */
  int defrag;
  /* AVANT_GC_PROOF=0: a complete collection always traces
   * (avant_gc_proof.c: the proof is never asked and nothing is logged). */
  int proof;
  /* AVANT_GC_VERIFY: the checkers of avant_gc_verify.c. */
  int verify;
  /* AVANT_GC_STATS: the statistics line at exit (avant_gc_stats.c). */
  int stats;
  /* AVANT_GC_STRESS: a young collection at every outermost
   * avant_gc_defer_enter and at every avant_alloc (runtime C's, and
   * generated code's: the inline allocation path
   * is never published under it), with the nursery on. A young
   * collection frees every unreached young object and S+ moves the
   * survivors of the blocks it evacuates, so a helper that holds a young
   * reference the collector does not know across one of these points
   * reads a moved or freed object at once. */
  int stress;
  /* stats, verify or stress: the single mutator's inline allocations are
   * read one by one when they are counted (inline_walk,
   * avant_gc_alloc.c). */
  int walk;
  /* AVANT_GC_VERIFY_STALL_MS: under the verifier, a
   * handshake that has waited this long for a thread to reach a safepoint
   * reports it and keeps waiting; 10000 by default, 0 never. */
  uint64_t stall_ms;
  /* verify or stress: the word a hole holds until something is allocated
   * in it (gc_poison_checked), drawn at random when the settings are
   * read. */
  uint64_t hole_poison;
} GcSettings;

/* The proof that the old heap is unchanged (avant_gc_proof.c holds the
 * argument and the code).
 *
 * Let F be the last full collection (or the program's start, when none
 * ran: no object is old then). At F's end every object that is not young
 * was marked by F, so it was reachable: these are the old objects. The
 * proof holds at a later moment when nothing below happened since F:
 *   - a reference word of an old object that named an old object at F
 *     no longer holds that reference (the log: the barrier's slow call,
 *     at an old object's first store since F, copies each such word of
 *     it, slot and value, before the store; the check reads each slot
 *     again);
 *   - an old object a root named at F is named by no root (roots: the
 *     referents of every frame slot, pin, task root and runtime-held slot
 *     at F's end; the check walks the roots again);
 *   - an old object was freed outside a collection, an old holder too
 *     large to log was stored into, the log grew past its limit, the
 *     program has more than one thread or no young generation (broken, a
 *     GcProofWhy: it stays until the next full collection ends).
 * Then every path F followed to every old object is intact, so every old
 * object is still reachable. If moreover no object became old or was
 * born old since F (grown: a young collection promoted one, an
 * allocation in mature space), every object that is not reachable is
 * young: a young collection frees exactly those, and is a complete
 * collection. If some did, the old objects are still all reachable, and
 * the sticky full collection (avant_gc_proof.c, "The sticky full
 * collection") traces only what is not old, from the roots and the
 * logged holders: it is complete too. A wrong proof frees nothing wrongly (the young collection
 * is the ordinary one); it would leave an unreachable old object in the
 * heap. Under AVANT_GC_VERIFY=1 the oracle (avant_gc_verify.c,
 * gc_verify_proof) checks the bookkeeping at every collection and the
 * conclusion wherever the proof holds. */
typedef enum GcProofWhy {
  PROOF_INTACT = 0,
  /* Objects became old (GcProof.grown, gc_proof_grow): the old objects
   * are still all reachable; a full collection is the sticky one. */
  PROOF_PROMOTED,  /* a young collection promoted an object */
  PROOF_MATURE,    /* an object was born in mature space */
  /* Sticky until the next full collection ends (GcProof.broken). */
  PROOF_FREED,     /* an old object was freed outside a collection */
  PROOF_BIG,       /* a store into an old holder too large to log */
  PROOF_LOG_FULL,  /* the log passed PROOF_LOG_MAX words */
  /* The three states in which nothing is logged. */
  PROOF_THREADS,   /* the program has more than one thread */
  PROOF_NURSERY,   /* AVANT_NURSERY=0: no young generation */
  PROOF_OFF,       /* AVANT_GC_PROOF=0 */
  /* The check's own findings. */
  PROOF_REF_LOST,  /* a logged holder no longer holds a logged reference */
  PROOF_ROOT_LOST, /* a saved root referent is named by no root */
  /* gc_collect's: the proof holds and the trace is run all the same,
   * because the young generation is large beside the old heap
   * (PROOF_YOUNG_PER_OLD). */
  PROOF_YOUNG_HEAVY
} GcProofWhy;

/* A complete collection whose proof holds runs as a young collection
 * when the young generation holds at most this many times the bytes the
 * last full collection found live, and as the trace otherwise. A young
 * collection's cost follows what survives of the young generation (it
 * copies, or promotes object by object: 160 instructions a node on a
 * chain of 200,000 that all survive, scenario 5 of the collector
 * benchmark, where the trace takes 50), the trace's follows everything
 * alive; the collector does not know what survives before it collects.
 * With this bound the trace it may run for nothing marks at most an
 * eighth of the bytes allocated since the last collection, and a program
 * with no old object yet (before its first full collection) is traced as
 * it always was. */
#ifndef PROOF_YOUNG_PER_OLD
#define PROOF_YOUNG_PER_OLD 8
#endif

/* A complete collection whose proof holds is the sticky full collection
 * (avant_gc_proof.c), not a young one, when the young generation holds
 * more than the old live bytes / PROOF_STICKY_YOUNG_DIV (and at most
 * PROOF_YOUNG_PER_OLD times them, where the trace runs): a young
 * collection copies a survivor (about 160 instructions a node where all
 * survive) and the next copies or promotes it again, the sticky mark
 * marks it once (about 50) and its fixed cost is a pass over the line
 * marks and the blocks. The collector benchmark's stable heap alone:
 * the forced collection after its 500,000-node chain was two young
 * collections of 3.7 MB, then a trace. */
#ifndef PROOF_STICKY_YOUNG_DIV
#define PROOF_STICKY_YOUNG_DIV 8
#endif

/* A trace the program asks for leaves the young generation young only
 * when the young bytes are at most the old live bytes / KEEP_YOUNG_DIV
 * (gc_collect): its young collection first copies what survives of them
 * (all of it, at worst, also what only a dead old holder remembers), and
 * an ordinary trace promotes it where it lies. At 1/8 the collector
 * benchmark's free of its 5,000,000-node chain, whose last budget a dead
 * remembered chain keeps alive, took 76 ms for 0.7. */
#ifndef KEEP_YOUNG_DIV
#define KEEP_YOUNG_DIV 64
#endif

/* An old holder with more payload than this is not logged: a store into
 * it breaks the proof (PROOF_BIG). 512 bytes: 64 reference words. Every
 * carded buffer (a large object) is above it. */
#ifndef PROOF_HOLDER_MAX
#define PROOF_HOLDER_MAX 512
#endif
/* The log's limit in words (two a logged reference): past it the proof is
 * broken (PROOF_LOG_FULL) and nothing more is logged until the next full
 * collection, so the barrier's slow call pays for at most this many words
 * a full-collection cycle. Under AVANT_GC_VERIFY=1 there is no limit and
 * every holder is logged whatever its size (the oracle reads the log). */
#ifndef PROOF_LOG_MAX
#define PROOF_LOG_MAX 4096
#endif

typedef struct GcProof {
  /* A GcProofWhy: PROOF_INTACT while the proof may still hold. */
  uint8_t broken;
  /* PROOF_PROMOTED or PROOF_MATURE, the first way an object became old
   * since F (gc_proof_grow); PROOF_INTACT while none did. */
  uint8_t grown;
  /* F's end left a side mark that is not an old object's (a trace that
   * left the young generation young marks young objects): the next full
   * collection cannot be the sticky one. */
  uint8_t no_sticky;
  /* F's end saved the line marks (lines_f). */
  uint8_t lines_saved;
  /* The anchors (avant_gc_proof.c, "Anchors"): the root referents F's mark
   * reached from no root marked before them, sorted at F's end; valid
   * (anchors_ok) only after an ordinary trace. */
  uint8_t anchors_ok;
  void **anchors;
  uint32_t anchors_n;
  uint32_t anchors_cap;
  /* The bytes the last full collection found live: the old objects'. */
  uint64_t old_live;
  /* The log: pairs of words, a reference word's address and the
   * reference it held at F. */
  void **log;
  uint32_t log_n;
  uint32_t log_cap;
  /* The logged holders (their LOGGED bits are cleared when the next full
   * collection begins). */
  void **holders;
  uint32_t holders_n;
  uint32_t holders_cap;

  /* The roots at F's end, in the order gc_proof walks them: pairs of
   * words, the root's word and the start of the object it names (NULL:
   * none). */
  void **roots;
  uint32_t roots_n;
  uint32_t roots_cap;
  /* The check's scratch: the saved referents whose root changed, and the
   * current roots' referents. */
  void **miss;
  uint32_t miss_n;
  uint32_t miss_cap;
  void **cur;
  uint32_t cur_n;
  uint32_t cur_cap;
} GcProof;

/* The collector's state: one
 * GcHeap, gc_heap (defined in avant_gc_heap.c), shared by every
 * collector unit and guarded by the world lock unless a field says
 * otherwise. The fields are grouped by the unit that owns them. What the
 * generated code reads or writes by name stays outside (the inline
 * allocation path's thread-locals and counters, avant_g_stats), as
 * does g_avant_shared, which the
 * runtime's other units read. Per-thread state is GcThread. */
/* A side array of the collector (a list it grows with realloc and never
 * shrinks: the noted list, the work list, the remembered set, the keep
 * list, the proof's holders): what the last two collections used of it
 * and how much of it may be resident (gc_side_settle, avant_gc_heap.c). */
typedef struct GcSide {
  uint64_t peak;     /* bytes used since the last settle */
  uint64_t prev;     /* what the collection before used */
  uint64_t touched;  /* bytes from its start that may be resident */
  void *seen;        /* the array and its capacity at the last settle */
  uint64_t seen_cap;
} GcSide;
enum { GC_SIDE_NOTED, GC_SIDE_WORK, GC_SIDE_REM, GC_SIDE_KEEP, GC_SIDE_HOLDERS, GC_SIDES };

typedef struct GcHeap {
  /* avant_gc_heap.c. The reservation: base is 4 MiB
   * aligned; reserved bytes from it are reserved, the first committed
   * of them committed (whole chunks, in order). The side tables are
   * reserved for the whole range and committed by the slice of each
   * chunk. */
  uint8_t *base;
  uint64_t committed;
  uint64_t reserved;
  Block *blocks;
  uint64_t *starts;
  uint64_t *marks;
  uint8_t *lines;
  /* The line marks' epoch: a line is
   * live when its mark equals it (line_live). A full collection advances
   * it instead of zeroing every block's marks (gc_line_epoch_advance);
   * young collections mark with it and never advance it, so marks
   * persist across them. 0 is never an epoch: a block entering use has
   * its marks zeroed. */
  uint8_t line_epoch;
  uint32_t *pages;
  /* The card table: one byte per CARD_SIZE bytes of the
   * range, nonzero when a store into a carded object marked it; reserved
   * for the whole range, committed with each chunk's slice. */
  uint8_t *cards;
  GcChunk *chunks;
  /* Chunks below the high-water mark that are CHUNK_FREE again. */
  uint64_t free_chunks;
  /* Every small chunk below it has no free block (blocks are taken
   * from the lowest chunk that has one, so high chunks drain and free up
   * whole). */
  uint64_t small_hint;
  /* The chunk gc_block_take took its last block from, while the next
   * block may be taken from it without a look at the chunk map: it is
   * chunks[small_hint], a small chunk, and not counted in
   * clean_empty_chunks (a block of it is in use, or a free one is
   * resident). NULL when that may no longer hold: a block was given back
   * to a lower chunk (gc_block_give), gc_heap_return returned or
   * decommitted something, a chunk changed its kind (gc_chunk_give). */
  GcChunk *small_take;
  /* Bytes of free blocks that are resident (not madvised). */
  uint64_t free_resident;
  /* The resident free bytes that are not free blocks (the dirty free
   * pages of large-object chunks, the free chunks that are dirty and
   * committed), and the chunks that are empty, not decommitted and hold
   * no resident free byte: with free_resident, what gc_heap_return starts
   * from instead of reading the chunk map (gc_chunk_account,
   * avant_gc_heap.c). */
  uint64_t free_resident_other;
  uint32_t clean_empty_chunks;
  /* The clock of gc_heap_return's hysteresis: a free block or
   * chunk is stamped with it when freed (idle) and returned only by a
   * later tick. It ticks at every full collection, and under candidate
   * S also at every young collection that gives empty young blocks back, so a
   * program that never runs a full collection
   * can return memory; under E it equals the full-collection count. */
  uint64_t return_clock;
  /* The heap's bytes at their highest since the last full collection
   * (cycle_peak, gc_note_cycle_peak), and what the last RETAIN_CYCLES full
   * collections found the program used beyond its live bytes (the peak
   * less the live bytes after each; retain_hist, a ring at retain_at):
   * gc_heap_return keeps the largest of them resident, so the memory one
   * cycle of the program needs is not given back for the next to fault
   * in again. */
  uint64_t cycle_peak;
  uint64_t retain_hist[RETAIN_CYCLES];
  uint32_t retain_at;
  /* The spaces (SPACE_*): each one's block list, bump cursor, fresh
   * bit and bytes (GcSpace). */
  GcSpace space[SPACE_COUNT];
  /* The mark work list. */
  void **work;
  uint32_t work_n;
  uint32_t work_cap;
  /* The work list's deepest point since the last settle (a full mark's;
   * a young trace's is at most its noted list's). */
  uint32_t work_hw;
  /* The side arrays' use (GcSide). */
  GcSide side[GC_SIDES];
  /* The type maps (avant_type_map), by type id. */
  TypeMap types[MAX_TYPES];
  uint8_t type_set[MAX_TYPES];
  /* Each type's reference words as a list, or TYPE_REFS_WALK
   * (EACH_REF_SLOT): indexed by any 16-bit
   * type id, AVANT_TYPE_PTRS included. */
  uint64_t refs[65536];

  /* avant_gc_alloc.c. Freed blocks kept for reuse (at most
   * CACHE_BLOCKS), still charged to heap_bytes. */
  Block *cache;
  int cache_n;
  /* (The C allocation cursor, its limit and the inline path's block are
   * per thread: GcThread.cur, .limit, .fast_block.) */
  /* Block bytes in use or cached, against set.heap_max. (E's copy
   * reserve, charged against it outside a collection, went with E:
   * S+'s copy is optional and stops at the limit.) */
  uint64_t heap_bytes;
  /* Set while a no-GC region takes a block past the heap limit. */
  int over_limit;

  /* avant_gc_los.c. Dead young large buffers kept for page-run reuse: up to
   * LOS_SPARE_SINGLE_MAX (2, 1 MiB) when single-threaded, scaling up to
   * min(nt * 8, LOS_SPARE_MAX) (4 MiB) when multi-threaded. Their pages stay
   * allocated, start bits clear (no lookup finds them). */
#define LOS_SPARE_MAX 64
#define LOS_SPARE_SINGLE_MAX 2
#define LOS_SPARE_BUDGET (1024u * 1024u)
#define LOS_SPARE_MT_BUDGET_MAX (4u * 1024u * 1024u)
  AvantHeader *los_spares[LOS_SPARE_MAX];
  int los_spare_n;
  uint64_t los_spare_bytes;
  /* The page-run bytes of every large object (the spare excluded): the
   * peak decomposition's pk_large and the stats line's los_now_bytes. */
  uint64_t large_bytes;
  /* Bytes and count of young large objects. They do not move. A young
   * collection frees the ones the mark does not reach. Their bytes are
   * also counted in avant_nursery_held, the one young budget. */
  uint64_t young_large;
  /* Young large bytes allocated or extended since the last young/full
   * collection, so live young-large survivors cannot re-trigger a collection
   * on every subsequent small-LOS allocation. */
  uint64_t young_large_new;
  int young_large_n;
  /* The young-allocation clock: young bytes
   * allocated before the last collection (young_clock), and the young
   * bytes that collection left counted (young_carried, aged survivors and
   * young large objects that stay young), so the clock now is young_clock
   * + avant_nursery_held - young_carried (gc_young_clock_now). A young
   * large object's birth time is stamped in the 8 bytes before its header
   * (the run's padding, avant_gc_los.c). */
  uint64_t young_clock;
  uint64_t young_carried;
  /* The large-object bytes the running young collection marked (the
   * los family's live sample without a walk). */
  uint64_t young_large_live;
  /* The large-object chunks (CHUNK_LARGE), in the order they were made:
   * the first fit looks in each, in this order. */
  uint32_t *lchunks;
  uint32_t lchunks_n;
  uint32_t lchunks_cap;

  /* avant_gc_remset.c. The remembered set (object remembering). (E's
   * per-entry rem_dirty and its frontier policy went with E: S+ empties the
   * set at every young collection.) */
  void **remset;
  uint32_t rem_n;
  uint32_t rem_cap;
  /* (rem_mu, the lock barriers of a shared program took, is gone: each
   * thread remembers into its own buffer, GcThread.rembuf,
   * and only a collection, with every other thread stopped, or an
   * unregistering thread under the world lock, writes the set.) */
  /* The keep list: the holders a young collection found naming a young
   * object that stays young across it (gc_rem_keep_young_holders). */
  void **keep;
  uint32_t keep_n;
  uint32_t keep_cap;

  /* avant_gc_sticky.c. The noted list: every
   * object a young collection flags MARKED (its "traced this cycle" bit):
   * the young objects it reaches, the mature and large objects it scans, the
   * remembered objects. gc_clear_noted clears exactly those
   * when the collection ends, so no MARKED outlives the collection that
   * set it and no later young collection reads a stale one as "already
   * scanned". Full collections mark in the side bitmap and never touch
   * MARKED. The marks used to be cleared by a walk of every object
   * of every space (clear_mark_flags). An entry is the payload address
   * with tag bits in its three low bits (NOTED_*, below); gc_noted_object
   * gives the address. */
  void **noted;
  uint32_t noted_n;
  uint32_t noted_cap;
  /* One past the last entry the running collection's copy did not move
   * (UINT32_MAX when no copy ran): gc_clear_noted reads no entry from
   * there on. */
  uint32_t noted_hi;
  /* Holders the fix-up walks besides the list's NOTED_FIX entries
   * (avant_gc_sticky.c, fix_extra_add). */
  void **fix_extra;
  uint32_t fix_extra_n;
  uint32_t fix_extra_cap;
  /* The carded buffers the running young collection marked, in
   * the order it marked them (avant_gc_sticky.c, note_carded):
   * gc_cards_settle's objects. */
  void **carded;
  uint32_t carded_n;
  uint32_t carded_cap;
  /* A young collection tenures every reached young large object (a fixed
   * AVANT_YOUNG_MB, or S_LARGE_AGE 1; gc_reclaim_young_large). */
  int force_tenure;

  /* avant_gc_sticky.c and the young allocator (candidate S).
   * young_blocks: the young blocks, every block
   * young allocation took a hole in since the last collection (each has
   * young_hi set). part_blocks: blocks of the mature list young
   * allocation may take next, ones with free lines among live ones (the
   * young sweep and a full collection's sweep leave them; an entry may
   * have been used up by mature allocation since, or be the mature
   * cursor's block, and is then skipped). Wholly free blocks go back to
   * their chunks (before, a free_blocks list kept them in
   * mature space until a full collection).
   * Each thread's young cursor, its overflow block (the young block
   * medium objects go to when the current hole cannot hold them, Immix's
   * overflow allocation) and cur_whole (the young cursor's hole is a
   * whole block, S_INLINE_HOLES) are the thread's own (GcThread.ycur,
   * .overflow, .cur_whole): a young block belongs to
   * the one thread whose cursor took it until the next collection. */
  Block **young_blocks;
  uint32_t young_blocks_n;
  uint32_t young_blocks_cap;
  Block **part_blocks;
  uint32_t part_blocks_n;
  uint32_t part_blocks_cap;
  /* mature_drop_empty's scratch (avant_gc_sticky.c): the emptied young
   * blocks it unlinked from each of the mature space's two stacks. */
  Block **dropped;
  uint32_t dropped_cap;
  /* AVANT_GC_VERIFY: the blocks the last young sweep
   * left with free lines, held back from part_blocks until the next
   * collection begins (the lost-reference check, avant_gc_verify.c). */
  Block **verify_holes;
  uint32_t verify_holes_n;
  uint32_t verify_holes_cap;
  /* Each held block's swept line range, [lo, hi) (one entry per
   * verify_holes entry): its freed lines hold GC_POISON until it is
   * released (gc_verify_held_lines). */
  uint8_t (*verify_holes_range)[2];
  uint32_t verify_holes_range_cap;
  /* young_sweep_checked's last block's swept range, read by its caller. */
  uint8_t swept_lo;
  uint8_t swept_hi;
  /* S+: whether the running young collection may copy (always, today);
   * the block copies go to; copied_bytes when it began. splus_age: the
   * collection copies first survivors into survivor blocks (YOUNG_AGE 2,
   * not a fixed AVANT_YOUNG_MB); splus_sdst the survivor block they go
   * to, surv_blocks the survivor blocks this collection took (young
   * blocks from its end on), aged_now the bytes it aged. */
  int splus_on;
  Block *splus_dst;
  uint64_t splus_copied0;
  int splus_age;
  Block *splus_sdst;
  Block **surv_blocks;
  uint32_t surv_blocks_n;
  uint32_t surv_blocks_cap;
  uint64_t aged_now;
  /* One byte per block of the committed heap, nonzero for a block the
   * running young collection moves objects out of (1 SPLUS_EVAC, 2
   * SPLUS_PART): the copy's test of every survivor and the fix-up's test
   * of every field it rereads, instead of block records. Set when the blocks
   * are chosen,
   * cleared by splus_finish. A defragmenting full collection uses it the
   * same way for the mature blocks it evacuates, between its copy and the
   * end of its fix-up (avant_gc_defrag.c). */
  uint8_t *evac_map;
  uint64_t evac_map_n;
  /* An entry of the map is set (splus_finish clears them). */
  int evac_any;

  /* avant_gc_alloc.c. Late start bits (the
   * comment "Late start bits" there): the runs of objects the single
   * mutator's inline path allocated since the last collection whose start
   * bits are not all set, each [lo, hi), headers end to end (the path's
   * objects and the C allocations among them), in the order the cursor
   * made them (a block's runs are consecutive: the young cursor never
   * comes back to a block); a run whose bits were set since is empty
   * (lo == hi). lazy_hi: where the last run ends while the cursor may
   * still continue it (the same hole, nothing built since), else NULL.
   * lazy_idx: one entry per block of the committed heap, 1 + the index
   * of the block's first run that may still be unbuilt, or 0;
   * lazy_open: the blocks with a nonzero entry. All zero and empty
   * between a collection's end and the next inline allocation, and
   * always in a shared program. */
  struct GcLazyRun {
    uint8_t *lo;
    uint8_t *hi;
  } *lazy;
  uint32_t lazy_n;
  uint32_t lazy_cap;
  uint8_t *lazy_hi;
  uint32_t *lazy_idx;
  uint64_t lazy_idx_n;
  uint32_t lazy_open;
  /* AVANT_GC_VERIFY's eager comparison (avant_gc_verify.c,
   * gc_verify_starts_*): veager, one bit per granule of the committed
   * heap as gc_heap.starts, the start bits the inline path's objects
   * would have had if the path had set them (written when each run is
   * counted); vsaved, the real start words of the young blocks as the
   * collection found them. */
  uint64_t *veager;
  uint64_t veager_n;
  uint64_t *vsaved;
  uint64_t vsaved_n;
  /* The real words while the eager ones stand in for them
   * (gc_verify_starts_eager). */
  uint64_t *vtmp;
  /* Those young blocks (the collection resets its own list before it
   * ends). */
  Block **vblocks;
  uint32_t vblocks_n;
  uint32_t vblocks_cap;
  int vswapped;
  uint32_t vlazy_open;

  /* avant_gc_defrag.c: the evacuated blocks a defragmenting full
   * collection frees once every reference is rewritten. */
  BlockSet def_release;
  /* The destination block the last evacuation filled last, or NULL: not a
   * candidate of the next evacuation.
   * Cleared when the block is freed (gc_cache_or_free_block). */
  Block *def_last;


  /* avant_gc_verify.c. vnoted: the objects verify_trace flagged VSEEN
   * (its visited bit), cleared when each check ends (no
   * whole-heap clearing walk follows any more). */
  void **vnoted;
  size_t vnoted_n;
  size_t vnoted_cap;
  /* The reports of gc_verify_sticky (S+'s checks after a young
   * collection's trace and copy). */
  uint64_t verify_untraced;
  /* The remembered-set check (gc_verify_remembered): the objects R1'
   * names this cycle (MARKED) and the missing barriers reported. */
  void **rnamed;
  size_t rnamed_n;
  size_t rnamed_cap;
  uint64_t missing_barriers;
  /* The stale-mark check (gc_verify_no_stale_marks): the stale header marks
   * reported. */
  uint64_t stale_seen;
  /* The lost-reference check: its reports, precise and
   * on use, and the freed blocks it holds PROT_NONE until the next
   * collection (linked by next). */
  uint64_t verify_lost;
  /* The incremental verifier (avant_gc_verify.c,
   * gc_verify_begin): sd_mode is 1 when soft-dirty tracking works (probed
   * once at start-up, gc_verify_init), else 0 and every check is whole as
   * before; v_whole and v_incr count the whole and the incremental
   * verifications, v_pages_checked and v_pages_skipped the heap pages an
   * incremental one read and the clean pages it proved untouched. */
  int sd_mode;
  uint64_t v_whole;
  uint64_t v_incr;
  uint64_t v_pages_checked;
  uint64_t v_pages_skipped;
  /* The incremental reachability checks: the young
   * collections whose M and T were both incremental, and the incremental
   * checks that found a candidate and ran the whole check. */
  uint64_t v_tincr;
  uint64_t v_fallback;
  Block *quarantine;
  uint32_t quarantine_n;
  /* The freed large runs it holds (header, protected range, state, the
   * collection that freed it or the last one before a growth dropped it,
   * and whether a growth dropped it: 1 a Buf's storage, 2 another
   * runtime buffer). */
  struct GcHeldRun {
    AvantHeader *h;
    uint8_t *lo;
    uint8_t *hi;
    int state;
    int drop;
    uint64_t coll;
  } *held_runs;
  uint32_t held_runs_n;
  uint32_t held_runs_cap;
  /* No cap on what it holds (once it held at most 4,096 blocks
   * and 256 runs, past which freed memory was reused unchecked): the most
   * blocks and runs held at once, and the freed blocks and runs it could
   * not protect (a refused mprotect, the mapping-count limit) or not hold
   * (no memory for the record), which the stats line reports. */
  uint32_t v_held_blocks_max;
  uint32_t v_held_runs_max;
  uint64_t v_unprotected;

  /* avant_gc_collect.c. (collecting, the running collection's flag, is
   * the collecting thread's own: GcThread.collecting;
   * every other thread is stopped or native meanwhile.) */
  int inited;
  /* Set while a stress point's young collection runs (it makes no
   * sizing decision). */
  int stress_now;
  /* An allocation inside a no-GC
   * (defer) region that went past AVANT_HEAP_MAX_MB. The full collection
   * it needed runs at the first collection point after the region: the
   * next gc_maybe_collect, which the allocation fast paths (C and inline)
   * reach because they stay off while this is set. */
  int limit_pending;
  /* Consecutive heap-limit full collections after
   * less than one block of allocation, and the allocation count at the
   * last one (limit_progress_check, avant_gc_collect.c). */
  int limit_strikes;
  uint64_t limit_full_at;
  uint64_t mature_since_full;
  /* The part of mature_since_full that young collections promoted (for
   * the full collection's cause, ctr.why). */
  uint64_t promoted_since_full;
  /* The last young collection's survival exceeded half its young bytes
   * (young_size). */
  uint8_t young_high_prev;
  /* The last young collection's survival exceeded YOUNG_GROW_PCT percent
   * of its young bytes (young_size: the budget's growth). */
  uint8_t young_grow_prev;
  /* The tenured phase (gc_sticky_retire, avant_gc_sticky.c): on, the
   * retirements left before the next probe, and the probes' interval. */
  uint8_t tenure_on;
  uint32_t tenure_left;
  uint32_t tenure_gap;
  /* Mature growth that triggers the next full collection:
   * FULL_TRIGGER_MIN before the first one, then
   * max(FULL_TRIGGER_MIN, (HEAP_FACTOR - 1) * the scanned live bytes it
   * left + its plain large live bytes / PLAIN_LARGE_DIV).
   * Before, twice the live set plus 4 MiB capped at 32 MiB: the cap made
   * a program with a large live set collect too often for its size. */
  uint64_t full_trigger;
  /* The plain large bytes (AVANT_TYPE_BYTES) the last full collection's
   * sweep found live, a part of its live bytes (the trigger above). */
  uint64_t plain_large_live;
  /* (The bytes allocated inside a thread's outermost no-GC region and
   * its entry's address are the thread's own:
   * GcThread.region_bytes, region_site.) */
  /* avant_gc_collect was called inside a no-GC region (RC4): the first
   * collection point after it runs the full collection. */
  uint8_t explicit_pending;
  /* AVANT_GC_STRESS=1: the line marks every young block
   * had when the young collection began (LINES_PER_BLOCK bytes per entry
   * of young_blocks), for the mixed blocks the stress mode evacuates. */
  /* This full collection's mark sets the late start bits in its loop
   * (avant_gc_mark.c, gc_mark_roots); else gc_lazy_build_live does. */
  uint8_t mark_bits;
  /* This full collection leaves the young generation young
   * (gc_collect's comment where it is chosen; avant_gc_mark.c,
   * gc_mark_roots): the mark marks through young objects without
   * promoting them or marking their lines, the survivor blocks stay
   * young blocks through the sweep. keep_yold: the mark met a young
   * object that names an old one, and the collection went back to an
   * ordinary trace. keep_young_live: the young bytes it marked. */
  uint8_t keep_young;
  uint8_t keep_yold;
  uint64_t keep_young_live;
  /* keep_full: this trace that leaves the young generation young was
   * due by allocation (or the development build's trigger): its mark
   * goes on through a young object that names an old one, instead of
   * going back to an ordinary trace, and the proof is broken after it
   * (no path of old objects is known to reach every old object). */
  uint8_t keep_full;
  /* keep_large: this ordinary trace leaves young large buffers young
   * (FULL_KEEP_LARGE); keep_large_k0: the keep list's length when it
   * started (their holders follow). */
  uint8_t keep_large;
  uint32_t keep_large_k0;
  /* The sticky full collection (avant_gc_proof.c): this full collection
   * marks from the roots and the logged holders and stops at every old
   * object (gc_collect sets it, gc_mark_roots reads it). lines_f: the
   * line marks as the last full collection left them (one byte a line,
   * as lines; reserved at the first save, gc_proof_lines_save). */
  uint8_t sticky;
  uint8_t *lines_f;
  /* The save that wrote each block's slice of lines_f (one word a block
   * of the reservation): a slice is F's when its word is lines_f_gen. */
  uint32_t *lines_f_block;
  uint32_t lines_f_gen;
  /* This young collection evacuates blocks with mature lines too: the
   * stress mode, a complete collection, and an aging young collection
   * for the blocks whose survivors fill at most MIXED_EVAC_LINES lines
   * (gc_sticky_collect); evac_lines is the collection's sparse test for
   * them (SPLUS_SPARSE_LINES or MIXED_EVAC_LINES). */
  uint8_t evac_mixed;
  uint8_t evac_lines;
  /* The young cycles' retention (YOUNG_RETAIN): the heap's bytes at
   * their highest since the last young collection's return
   * (gc_note_cycle_peak), and what the young cycles used beyond the
   * heap, kept resident by gc_heap_return, decaying by an eighth at
   * each such return. */
  uint64_t young_peak;
  uint64_t young_keep;
  /* The line marks, before the trace, of this collection's young blocks
   * with mature lines (evac_mixed): stress_mixed[i] says young block i
   * has mature lines, and its live lines are the MIXED_SNAP_BYTES bytes
   * (a bit a line) at stress_lines + mixed_slot[i] * MIXED_SNAP_BYTES,
   * one slot a mixed block only (a copy of every young block's 128 marks
   * cost an aging young collection that takes them a resident 256 KB at
   * a 32 MiB budget: Binarytrees::Obj, Etc::GameOfLife +0.4% peak). */
  uint8_t *stress_lines;
  uint8_t *stress_mixed;
  uint32_t *mixed_slot;
  uint32_t stress_lines_cap;
  uint32_t mixed_cap;
  /* The live bytes the last collection measured; the allocation count
   * at the last full or complete collection, and the bytes allocated from
   * there that make a full collection due (ALLOC_FULL_PCT). */
  uint64_t live;
  /* The live bytes the last full or complete collection found, and
   * whether the young budget may grow past YOUNG_SMALL_CAP (young_cap,
   * avant_gc_collect.c): set by each full collection that finds dead
   * much of what entered mature space since the last one. */
  uint64_t full_live;
  uint8_t young_big;
  uint64_t last_full_at;
  uint64_t alloc_full_due;
  /* mature_since_full at the last budget collection (ALLOC_FULL_QUIET_DIV). */
  uint64_t alloc_mature_prev;
  GcSettings set;

  /* avant_gc_roots.c. The registered threads (GcThread.reg), the world
   * lock that allocation and collection take, the depth of defer
   * regions, the pins. */
  ThreadReg *threads;
  pthread_mutex_t world;
  pthread_mutex_t threads_mu;
  /* avant_gc_safepoint.c. The handshake: its own lock, used only by the
   * collector, the safepoint and native transitions and thread registration
   * (rule 1: never held with a runtime lock a stopped thread could wait for);
   * stopped_cv wakes the collector when a thread stops or turns native,
   * resume_cv wakes the stopped threads when the collection is done. The
   * request flag itself is avant_gc_requested (generated code polls it). */
  pthread_mutex_t hs_mu;
  pthread_cond_t hs_stopped_cv;
  pthread_cond_t hs_resume_cv;
  /* (defer, the process-wide no-GC depth, is gone: each
   * thread's own, GcThread.nogc, is the region.) */
  PinEnt *pins;
  PinEnt *pin_free;
  /* The task roots (avant_gc_task_root_add): spawned
   * tasks' capture records, under the world lock. */
  AvantGcTaskRoot *task_roots;

  /* avant_gc_proof.c: the proof that the old heap is unchanged. */
  GcProof proof;

  /* avant_gc_stats.c. */
  GcCounters ctr;

  /* The check modes (avant_gc_alloc.c, inline_check; avant_gc_verify.c,
   * gc_verify_poison_strings): the strings the runtime's inline path
   * made that held the hole's poison when their run was read, each with
   * the first such word's index, waiting for a collection to say whether
   * the program still holds them. Last in the struct, so no other
   * field's offset depends on it. */
  struct GcPoisonStr {
    void *obj;
    uint32_t word;
  } *pstr;
  uint32_t pstr_n;
  uint32_t pstr_cap;
} GcHeap;

extern GcHeap gc_heap;

/* GcHeap.cycle_peak, where the heap's bytes grow (a block taken, a large
 * object's run). */
static inline void gc_note_cycle_peak(void) {
  if (gc_heap.heap_bytes > gc_heap.cycle_peak) {
    gc_heap.cycle_peak = gc_heap.heap_bytes;
  }
  if (gc_heap.heap_bytes > gc_heap.young_peak) {
    gc_heap.young_peak = gc_heap.heap_bytes;
  }
}

/* A mutator thread's collector state: gc_thread, thread-local, defined
 * in avant_gc_roots.c. */
typedef struct GcThread {
  /* The thread's free frames (its innermost frame is avant_gc_top,
   * avant_gc.h: runtime C's scopes push onto it
   * inline). */
  Frame *frame_free;
  /* Every frame avant_gc_enter allocated on this thread, free or on its
   * chain (CFrame.all), so a thread that exits inside a callback frees the
   * ones still on its chain too: the chain itself is
   * not walked at exit, since the exit unwound the stacks its generated
   * records lived in. */
  struct CFrame *frame_all;
  /* avant_gc_quiet_enter's depth: root registration is skipped inside. */
  int quiet;
  /* avant_alloc_in_mature(1): this thread allocates in mature space. */
  int alloc_mature;
  /* The next large Bytes this thread allocates keeps whatever its pages
   * held (avant_alloc_bytes_unzeroed): set only around that call. */
  int los_nozero;
  /* The thread's registration (gc_heap.threads), its frame head and
   * stack bounds. */
  ThreadReg reg;
  /* Runtime-held references: thread-local slots of
   * the runtime's other units that hold a heap reference, registered by
   * avant_gc_add_root (once each, by the thread that owns them). A
   * collection reads and rewrites them like root slots. */
  void **roots[GC_THREAD_ROOTS];
  uint32_t nroots;
  /* Per-thread lock-free call-pin stack for avant_pin / avant_unpin.
   * Materialized into gc_heap.pins at STW start and dematerialized before
   * resuming mutators so multi-threaded FFI calls never contend on gc_heap.world. */
#define GC_LOCAL_PIN_CAP 16
  _Atomic(void *) local_pins[GC_LOCAL_PIN_CAP];
  atomic_uint local_pin_n;
  /* The handshake (avant_gc_safepoint.c). native: the
   * depth of avant_gc_native_begin/end; native_on: the outermost begin
   * changed the state (it does not inside a no-GC region or on an
   * unregistered thread); nogc: this thread's own no-GC region depth (a
   * thread never stops inside one); collector: this thread holds the
   * request (it is collecting); foreign: registered by its first
   * avant_gc_enter and not the first thread (a C library's thread: native
   * between callbacks, rule 4); base_native: such a thread left its
   * outermost frame and is native until its next avant_gc_enter. */
  int native;
  int native_on;
  int nogc;
  int collector;
  int foreign;
  int base_native;
  /* The record avant_gc_frame_enter linked as the thread's outermost
   * frame (avant_gc_top was null), while it is linked: the checked
   * mode's gc_verify_frames asks that an in-place record at the bottom
   * of a chain be this one. */
  Frame *base_frame;
  /* The thread's allocation cursors (per thread since the handshake stops the
   * world for a collection; they were gc_heap's, one per process, so only one
   * thread could allocate young). cur and limit: the C cursor's block and its
   * hole's limit (the cursor itself is the thread's avant_gc_bump);
   * fast_block: the block the inline path is published on; ycur: the young
   * cursor's block (a young block, owned by this thread until the next
   * collection); overflow: its young overflow
   * block; cur_whole: ycur's hole is a whole block. A collection clears
   * every thread's (gc_alloc_stop_all, avant_gc_alloc.c).
   *
   * Hole accounting (a shared program, fast_ok 2 below): the slow
   * path charges the rest of the young hole it hands the thread,
   * [tl_start, tl_end), to the one young budget (avant_nursery_held) and
   * the thread then bumps in it without the world lock (the inline path
   * and avant_alloc's fast path); the counters are made exact (the bytes
   * used counted, the rest given back) at the thread's next slow
   * allocation, at every collection, and when it unregisters
   * (gc_tl_settle). tl_end NULL: nothing is charged. bump_p, limit_p and
   * limit_mt_p are the addresses of the thread's avant_gc_bump,
   * avant_gc_limit and avant_gc_limit_mt, so a collector on another
   * thread can read its cursor and clear them while this one is stopped.
   *
   * The inline path's state (once the
   * thread-locals avant_gc_fast_ok and avant_gc_limit, which generated
   * code read): fast_ok is 0 (the path may not run), 1 (the program has
   * one thread: the path's allocations are counted from the cursor,
   * mark) or 2 (hole accounting). Generated code does not read it: it
   * compares its cursor with the limit the runtime publishes, the hole's
   * capped by the young budget
   * (avant_gc_limit for an unshared module, avant_gc_limit_mt for a
   * shared one; gc_fast_publish, avant_gc_alloc.c), which is null
   * whenever the path may not run. mark: in state 1, the cursor up to
   * which the counters (allocated bytes, the bytes since the last
   * collection, the young budget's held bytes) and Block.bump are exact;
   * the inline path's allocations since are [mark, avant_gc_bump), and
   * gc_alloc_sync counts them. NULL in the other states. */
  Block *cur;
  uint8_t *limit;
  Block *fast_block;
  Block *ycur;
  Block *overflow;
  int cur_whole;
  uint8_t *tl_start;
  uint8_t *tl_end;
  uint8_t **bump_p;
  uint8_t **limit_p;
  uint8_t **limit_mt_p;
  uint32_t fast_ok;
  uint8_t *mark;
  /* AVANT_GC_STRESS=1: the cursor where
   * avant_alloc_slow last made room for one object and answered null
   * (the inline path takes it at once and the cursor moves); NULL
   * otherwise. A call that finds the cursor still there allocates
   * itself, so no request is ever answered null twice. */
  uint8_t *redo;
  /* avant_alloc_slow ran the stress point of the allocation it then
   * hands to avant_alloc (one the inline path does not serve after all):
   * avant_alloc skips its own, once. */
  int stress_done;
  /* The thread's remembered-set buffer (MMTk's modbuf):
   * in a shared program a barrier appends the object it remembers here,
   * without a lock (the header's REM or REMC bit, set by an atomic or,
   * says it is remembered once); every collection merges every thread's
   * buffer into gc_heap.remset after the handshake (gc_rem_merge_all),
   * and an unregistering thread merges its own. rem_adds counts its adds
   * for ctr.rem.adds. */
  void **rembuf;
  uint32_t rembuf_n;
  uint32_t rembuf_cap;
  uint64_t rem_adds;
  /* Per-thread collector state (they were
   * gc_heap's): collecting, set while this thread runs a collection
   * (barriers and allocation read it; no other thread runs meanwhile);
   * the bytes allocated inside this thread's outermost no-GC region and
   * the address its helper entered it from (for "heap limit in a no-GC
   * region"). The region's depth is nogc,
   * above. */
  int collecting;
  uint64_t region_bytes;
  void *region_site;
  /* `gc.hold { }` (std.gc): hold, the depth of this
   * thread's holds (nested holds are one); while it is above zero no
   * collection this thread would start runs (gc_maybe_collect returns,
   * a young collection `gc.collect()` asks for is noted in hold_young),
   * and the heap limit is the no-GC region's (the hold's own
   * allocations, counted from hold_base, past the limit stop the program
   * with "heap limit in a no-GC region"). Unlike nogc it is no region:
   * the thread still stops at safepoints and turns native at blocking
   * waits, so other threads' collections run as before (they may move
   * what it holds; generated code roots everything). The outermost
   * end (avant_gc_hold_end) is a collection point that runs what fell
   * due inside. hold_site: the outermost entry's caller, for the
   * message. Inactive under AVANT_GC_STRESS=1. */
  int hold;
  int hold_young;
  uint64_t hold_base;
  void *hold_site;
  /* This thread's root calls (gc_ctr_add's comment). */
  GcRootCounters root_ctr;
} GcThread;

extern __thread GcThread gc_thread;

/* Every task root's slot (all threads': the list is global, under the
 * world lock the collector holds). Its object may
 * move like any rooted object (S+'s copy and defragmentation rewrite the
 * slot); until then it was PINNED while rooted, because the worker read
 * it while other threads collected. (A constant's slot is no root: its
 * value lives outside the collected heap, avant_const_ready.) */
#define EACH_TASK_ROOT(SLOT, BODY)                                       \
  do {                                                                   \
    AvantGcTaskRoot *etr_r_;                                             \
    for (etr_r_ = gc_heap.task_roots; etr_r_; etr_r_ = etr_r_->next) {   \
      void **SLOT = &etr_r_->obj;                                        \
      BODY;                                                              \
    }                                                                    \
  } while (0)

/* Opt-in GC finalizers (runtime/avant_gc_collect.c). */
void gc_finalizers_visit_roots(void (*fn)(void **slot));
void gc_finalizers_young_sweep(void);
void gc_finalizers_forward(void);
int gc_finalizers_active(void);

/* Every runtime-held reference slot of every registered thread (it
 * replaces the callback into avant_hash.c, avant_hash_walk_tls; every
 * thread's, since the safepoint handshake stops the others: before it,
 * only the collecting thread's were visited), and
 * the collecting thread's own when it is not registered. */
static inline void gc_each_runtime_root(void (*fn)(void **slot)) {
  ThreadReg *t;
  uint32_t i;
  for (t = gc_heap.threads; t; t = t->next) {
    if (t->owner) {
      for (i = 0; i < t->owner->nroots; i++) {
        fn(t->owner->roots[i]);
      }
    }
  }
  if (!gc_thread.reg.head) {
    for (i = 0; i < gc_thread.nroots; i++) {
      fn(gc_thread.roots[i]);
    }
  }
  gc_finalizers_visit_roots(fn);
}

/* avant_gc_heap.c */
void gc_heap_reserve(void);
Block *gc_block_take(void);
void gc_block_give(Block *b);
uint64_t gc_chunk_take(uint64_t n);
int gc_chunk_take_at(uint64_t first, uint64_t n);
void gc_chunk_give(uint64_t c);
void gc_chunk_account(uint64_t c, int sign);
void gc_return_pages(void *p, size_t len);
void gc_heap_return_all(void);
void gc_heap_return(uint64_t live);
void gc_side_use(int which, uint64_t bytes);
void gc_side_settle(int full);
void gc_mature_normalize(void);
int gc_type_word_is_ref(const AvantHeader *h, size_t w);
void gc_type_refs_update(uint32_t id);
__attribute__((noreturn)) void gc_die(const char *msg);
/* A stop for the program's environment or settings (the heap limit, no
 * memory): status 1 as a trap, never a task's (avant_gc_heap.c). */
__attribute__((noreturn)) void gc_stop(const char *msg);
__attribute__((noreturn)) void gc_heap_limit_stop(void);
void *gc_xrealloc(void *p, size_t n);
void gc_work_push(void *p);
int gc_block_live_lines(Block *b);
int gc_block_any_live(const Block *b);
int gc_sweep_block_lines(Block *b, int lo, int hi, uint64_t *freed);
size_t gc_obj_total(const AvantHeader *h);
int gc_is_heap_payload(void *p, Block **ob, AvantHeader **ol);
void *gc_object_payload(void *p, Block **ob, AvantHeader **ol);
void gc_foreach_block_object(Block *b, void (*fn)(AvantHeader *, Block *));
void gc_zero_line_marks(Block *list);
void gc_clear_side_marks(void);
void gc_line_epoch_advance(void);

/* avant_gc_alloc.c */
void gc_reset_block_bump(Block *b);
void gc_cache_or_free_block(Block *b);
void gc_free_block_now(Block *b);
void gc_note_peak(void);
Block *gc_new_block(uint8_t space);
void gc_use_block(Block *b);
void gc_fast_clear(void);
void gc_clear_alloc_cur(uint8_t space);
void gc_alloc_stop_all(void);
int gc_sticky_tenure_ok(void);
int gc_sticky_retire_ok(void);
void gc_sticky_retire(void);
void gc_tl_settle(GcThread *t);
void gc_alloc_sync_slow(void);
void gc_lazy_build_block(Block *b);
void gc_lazy_build_all(void);
void gc_lazy_build_live(void);
void gc_lazy_drop(void);
/* Allocations generated code made without a call, counted when
 * AVANT_GC_STATS is set (inline_walk, avant_gc_alloc.c). */
extern uint64_t avant_inline_allocs;
void gc_alloc_thread_init(void);
void gc_alloc_thread_leave(void);
void gc_alloc_shared_now(void);

/* avant_gc_los.c */
size_t gc_large_bytes(const AvantHeader *h);
void gc_large_chunk_gone(uint64_t c);
AvantHeader *gc_large_next(LargeIter *it);
void gc_los_spare_drop(void);
uint64_t gc_los_spare_total_bytes(void);
void gc_release_large(AvantHeader *h);
void gc_reclaim_young_large(void);
void gc_sweep_large(void);
void *gc_los_alloc(size_t payload, uint32_t type_id);

/* avant_gc_remset.c */
void gc_keep_add(void *obj);
void gc_rem_full_scrub(void);
void gc_rem_keep_young_holders(void);
void gc_rem_keep_large_holders(void);
void gc_young_start_large(uint64_t bytes);
void gc_cards_settle(void);
void gc_rem_merge_all(void);
void gc_rem_thread_leave(void);
void gc_hdr_or(AvantHeader *h, uint16_t bits);
void gc_verify_consts(void);
uint64_t gc_const_region_bytes(void);
void gc_hdr_and(AvantHeader *h, uint16_t bits);

/* The young generation is S+: candidate S, the
 * in-place young collection, with the
 * opportunistic young copy (avant_gc_sticky.c: survivors of young blocks
 * are copied out when every reference to them is precise). Once a
 * build-time constant, GC_STICKY_COPY 0,
 * built S alone, with the copy compiled out: no build, test or gate
 * selected it, and every change to the young collection had to keep a
 * second arm compiling that nothing ran. It is deleted as a build; S's
 * mechanism is not: in-place promotion is what S+ does with every
 * survivor it does not copy (a kept block's, a block with mature lines,
 * a dense survivor block's, the candidates past the copy's budget).
 * gc_heap.splus_on, set at every young collection, is where a collection
 * that copies nothing would be chosen again.
 * SPLUS_SPARSE_LINES: a young block that held no
 * mature line is evacuated when its survivors' bytes fill at most this
 * many of its 128 lines. Measured at 32, 64, 96, 112 and 128: 128,
 * every such block, is the one
 * setting that recovers Etc::GameOfLife's locality (its long-lived cells
 * fill their blocks densely, so a sparse-only copy moves almost nothing:
 * 1.56 s at 96, 1.43 s at 128, E 1.42 s) and gives the compiler its
 * smallest heap (__emit-ll 277 MB at 128, 290 MB at 96, S 378 MB); its
 * cost is a copy of a dense live set that a later collection would not
 * have moved (Calculator::Interpreter 27 -> 44 MB, as under E). A block
 * that holds mature lines is never evacuated: it cannot be freed. */
#ifndef SPLUS_SPARSE_LINES
#define SPLUS_SPARSE_LINES 128
#endif
/* A young collection's blocks with mature lines (recycled blocks whose
 * holes young allocation took): their young survivors were promoted where
 * they lay at their first survival, so a short-lived holder allocated
 * there (a per-run work object built across a collection) became old at
 * once, and, dead, kept the young storage stored into it after that
 * through the remembered set until a full collection (Compress::LZWDecode:
 * 479 full collections, 2.1 GB of large storage promoted, 14.5 MB). When
 * the survivors fill at most MIXED_EVAC_LINES lines, an aging young
 * collection evacuates them as a complete collection evacuates sparse
 * ones: a first survivor ages in a survivor block and dies young
 * (LZWDecode: no full collection, 8.3 MB, 0.76 -> 0.58 s; BWTEncode
 * 17.2 -> 9.3 MB; Distance::NGram 12.6 -> 7.8 MB). The holes stay young
 * allocation's. 1 by measurement against 2, 4 and every line (the
 * complete collection's test) and against aging the survivors in place:
 * one line copies too little to cost anything measurable (Graph::AStar,
 * ParseMapping-Clever, LZWEncode, GameOfLife equal); 2 and 4 cost
 * ParseMapping-Clever 0.2-0.9% instructions, every line 4% (it copied
 * 22 MB more); aging in place held each such block out of allocation
 * for a cycle (LZWEncode +6-8% peak) and, at every line, made the
 * remembered set twice as busy (Graph::AStar +12%). Taking no recycled
 * hole for a young object had the same gains but left the holes
 * resident and unused (ParseDom-Pure +8.6%, LZWEncode +2%) and promoted
 * Matmul's rows in whole matrices (+10%). Compress::BWTDecode-Pure reads
 * 7.6 MB more at the peak under every one of these forms, outside the
 * heap's count, its cause not found. */
#ifndef MIXED_EVAC_LINES
#define MIXED_EVAC_LINES 1
#endif
#define MIXED_SNAP_BYTES (LINES_PER_BLOCK / 8)
_Static_assert(LINES_PER_BLOCK == 128, "a mixed block's snapshot is two 64-bit words");
/* The young cycles' retention: gc_heap_return keeps resident what the
 * last full collections' cycles used beyond the live bytes (retain_hist),
 * which only a full collection writes; a program that runs none (above:
 * LZWDecode once its holders die young) had a 4 MiB target at every
 * young collection's return, gave back its per-run buffers' runs and
 * faulted them in again (3,212 -> 127,658 page faults). Each young
 * collection that returns memory now records its cycle's use beyond the
 * heap (GcHeap.young_keep, the larger of it and the last value less
 * 1/YOUNG_RETAIN_DECAY), and the return keeps that too (LZWDecode 1,677
 * faults). */
#ifndef YOUNG_RETAIN_DECAY
#define YOUNG_RETAIN_DECAY 8
#endif
/* Block.kept under S+ during a young collection: the block holds a young
 * object named imprecisely (it stays in place), it is evacuated, or it
 * it held no mature line when the collection began (a candidate), or its
 * evacuation stopped at the heap limit (SPLUS_PART; YOUNG_EMPTY, 4, is
 * the young sweep's, avant_gc_sticky.c), or it is a survivor block. */
#define SPLUS_KEPT 1
#define SPLUS_EVAC 2
#define SPLUS_PURE 3
#define SPLUS_PART 5
/* A survivor block this collection copies aged survivors into (YOUNG_AGE
 * 2). */
#define SPLUS_SURV 6
/* A survivor block between collections
 * (SPLUS_WAS_SURV, set when it becomes a young block) and in the next
 * young collection while it is a candidate (SPLUS_PURE_AGED); it is
 * evacuated only when its survivors fill at most SPLUS_AGED_SPARSE_LINES
 * of its 128 lines, otherwise they are promoted in place: an aged object
 * that survives again is copied once, not twice. Measured at 128 (every
 * survivor block evacuated, the earlier rule), 96, 64, 32 and 0: the
 * compiler's __emit-ll copies 308 -> 168 MB at 96 and
 * below, its young pause 787 -> 716-719 ms at 64 and 32, peak_heap 228 MB
 * at every setting; Etc::GameOfLife copies 31.6 -> 19.1 MB; Sort and
 * Words unchanged (they hardly age). 64, half the block, is the sparse
 * test. */
#define SPLUS_WAS_SURV 7
#define SPLUS_PURE_AGED 8
/* AVANT_GC_STRESS=1: a young block that held mature
 * lines when the collection began; its young survivors are evacuated all
 * the same and its line marks restored from gc_heap.stress_lines. */
#define SPLUS_MIXED 9
/* Between collections: a block young
 * allocation took whole from the chunks since the last collection
 * (place, place_bump, young_overflow). Like a survivor block
 * (SPLUS_WAS_SURV) it has
 * no live line when the next young collection begins (a block entering
 * use has its marks zeroed, and only a collection marks lines), so that
 * collection does not read its line marks to learn it. */
#define SPLUS_FRESH 10
/* Under AVANT_GC_VERIFY=1, between a young collection and the next: a
 * block whose freed lines the young sweep poisoned and holds back
 * (gc_heap.verify_holes); no allocation takes its lines until the next
 * collection begins (gc_verify_held_lines). */
#define VERIFY_HELD 12
#ifndef SPLUS_AGED_SPARSE_LINES
#define SPLUS_AGED_SPARSE_LINES 64
#endif
/* A dense block (splus_evacuate): a pure young block whose survivors
 * fill more than SPLUS_DENSE_NUM / SPLUS_DENSE_DEN of the lines it was
 * allocated in is not copied. When more than half of the young bytes of
 * a collection that saw at least half a budget survive, and the one
 * before was such a collection too, its survivors are promoted where
 * they lie; in any other collection that ages survivors they age where
 * they lie (SPLUS_AGE_HERE: still young, the block a survivor block
 * until the next collection): a dense block's copy compacts nothing,
 * and a structure under construction at a collection (the collector
 * benchmark's tree churn) dies before the next one, so its copy and the
 * fix-up of its holders bought nothing (its young collections 204 M to
 * 157 M instructions, nothing copied; the unhinted Calculator::Ast's
 * peak heap 15.7 MB to 12.7 MB). Until then only the first collection
 * of a high-survival pair aged in place, every other one copied. The
 * pair's rule was measured on the
 * collector benchmark's chain build (copied 54.5 MB to 16 bytes, the
 * young collections' instructions 1,273 M to 582 M), the unhinted
 * binary-trees program (10.4 s to 5.0 s, 166 to 139 MB) and LangArena
 * at 1/2, 3/4 and 7/8: Etc::GameOfLife's cells are dense but not that
 * dense, and promoted instead of compacted by the copy they cost it
 * (its peak heap +7% at 1/2, its time +24% at 3/4); at 7/8 it copies as
 * before. */
#define SPLUS_DENSE_NUM 7
#define SPLUS_DENSE_DEN 8
/* A pure young block aged where it lies (above), during the collection
 * that chose it. */
#define SPLUS_AGE_HERE 11
/* The tenured phase's longest interval between two probes, in budgets
 * (gc_sticky_retire): the unhinted binary-trees program counts 16.54 G
 * instructions at 2, 15.35 G at 8 and 15.04 G at 32, at one peak heap;
 * the collector benchmark's scenarios do not move. */
#ifndef TENURE_GAP_MAX
#define TENURE_GAP_MAX 8
#endif
/* The survival that starts the phase and keeps it going: more than
 * TENURE_SURV_NUM / TENURE_SURV_DEN of a collection's young bytes, after
 * a collection where more than half survived. At 1/2 Etc::GameOfLife
 * (whose grids survive at more than half, not 7/8) entered it and ran
 * about 12% slower (3.17 s to 3.57 s), its old grids promoted in place;
 * at 3/4 and at 7/8 it does not, and the collector benchmark's chain
 * build and the unhinted binary-trees program count the same. */
#ifndef TENURE_SURV_NUM
#define TENURE_SURV_NUM 7
#define TENURE_SURV_DEN 8
#endif
/* The survival that starts the phase (the probes keep the one above):
 * more than TENURE_ENTER_NUM / TENURE_ENTER_DEN. A retired budget is
 * promoted in allocation order, its dead objects with it, where the
 * young copy places each survivor after what names it: Etc::GameOfLife's
 * build survives at 87-96% a collection, so at 7/8 it entered the phase
 * twice, its cells and their neighbor buffers stayed apart with the
 * dead smaller buffers between them, and its 500 generations over them
 * ran 14% slower (2.44 s against 2.84 s). A build that keeps everything
 * (the collector benchmark's chain, the unhinted binary trees, the
 * Graph tasks' rows created) survives at more than 31/32 and still
 * enters it. */
#ifndef TENURE_ENTER_NUM
#define TENURE_ENTER_NUM 31
#define TENURE_ENTER_DEN 32
#endif

/* avant_gc_sticky.c: the young generation (S+) and the noted list, and
 * the young allocator's block lists in avant_gc_alloc.c. */
void gc_clear_noted(void);
/* The noted list's tag bits (avant_gc_sticky.c says what each means): a
 * payload is 8-aligned, so its three low bits are free. */
#define NOTED_SURV ((uintptr_t)1)
#define NOTED_FIX ((uintptr_t)2)
#define NOTED_MOVED ((uintptr_t)4)
#define NOTED_TAGS ((uintptr_t)7)
static inline void *gc_noted_object(uint32_t i) {
  return (void *)((uintptr_t)gc_heap.noted[i] & ~NOTED_TAGS);
}
void gc_sticky_collect(int tenure, int evac_mixed);
void gc_sticky_full_begin(void);
void gc_sticky_full_end(void);
void gc_sticky_keep_drop(void);
int gc_keep_young_or_live(Block *b);
void gc_sticky_push(Block ***v, uint32_t *n, uint32_t *cap, Block *b);
void gc_evac_map_ensure(void);
/* AVANT_GC_STRESS_AGE (read only under AVANT_GC_STRESS=1, 3 to 255; 0
 * when it is unset or the stress mode is off): the young collections a
 * small object survives before the stress mode promotes it. Each survival
 * before the last is an aged copy, still young, so the object moves at
 * every one of them (avant_gc_sticky.c, stress_age_copy). It is not
 * kept in gc_heap, whose layout the default build's code reads. */
extern uint8_t gc_stress_age;

/* avant_gc_mark.c */
void gc_mark_roots(void);
int gc_keep_if_live(Block *b);
void gc_filter_blocks(Block **list, int (*keep)(Block *));

/* avant_gc_defrag.c */
void gc_block_set_add(BlockSet *s, Block *b);
void gc_block_set_seal(BlockSet *s);
int gc_block_set_has(const BlockSet *s, const Block *b);
void gc_defrag_evacuate(uint64_t live_lines_this);
void gc_defrag_release(void);

/* AVANT_GC_STRESS=1: freed memory is filled with GC_POISON. */
#define GC_POISON 0xdb
#define GC_POISON_WORD 0xdbdbdbdbdbdbdbdbULL
static inline void gc_poison(void *p, size_t n) {
  if (gc_heap.set.stress) {
    memset(p, GC_POISON, n);
  }
}
/* Under either check mode (AVANT_GC_VERIFY=1 or AVANT_GC_STRESS=1): a
 * hole handed to the young cursor (young_note_hole) is filled with the
 * hole poison before anything is allocated in it, so that a payload word
 * an allocation sequence failed to zero still holds it when inline_walk
 * reads the run. The hole poison is a word drawn at random when the
 * settings are read (gc_heap.set.hole_poison), not a fixed pattern: a
 * program's own data may be any bytes (a string of 0xdb bytes, a field
 * whose 64 bits are some constant), and a fixed pattern let such data
 * stop a correct program, while no program can aim at a word it cannot
 * know (one word of data matches it with odds of 2^-64). A missed
 * zeroing leaves the drawn word, which the check finds as it found the
 * fixed one. (Under the verifier the lines a young sweep frees in a
 * block it keeps are filled with GC_POISON and must still hold it when
 * they become allocatable again, gc_verify_held_lines: free lines, which
 * no correct program writes.) N is a whole number of lines. */
static inline void gc_poison_checked(void *p, size_t n) {
  if (gc_heap.set.verify | gc_heap.set.stress) {
    /* The first line by word stores, then the filled part copied after
     * itself, doubling: a hole of a few lines costs a few stores, a whole
     * block a few library copies (a loop of word stores over the whole
     * hole cost the stress mode a fifth more instructions; copies of 8,
     * 16, 32 ... bytes, a call each, cost the many small holes the stress
     * mode hands out). */
    uint64_t *w = (uint64_t *)p;
    uint8_t *b = (uint8_t *)p;
    uint64_t v = gc_heap.set.hole_poison;
    size_t first = n < LINE_SIZE ? n : LINE_SIZE;
    size_t done;
    size_t i;
    for (i = 0; i < first / sizeof(uint64_t); i++) {
      w[i] = v;
    }
    done = first;
    while (done < n) {
      size_t k = done < n - done ? done : n - done;
      memcpy(b + done, b, k);
      done += k;
    }
  }
}

/* avant_gc_verify.c */
void gc_verify_no_stale_marks(void);
void gc_verify_remembered(void);
void gc_verify_defrag(void);
void gc_verify_sticky(void);
void gc_verify_poison_strings(int full);
void gc_verify_lost(void);
void gc_verify_init(void);
void gc_verify_begin(int full);
void gc_verify_starts_note(const uint8_t *header);
void gc_verify_large_born(AvantHeader *h);
void gc_verify_starts_begin(void);
void gc_verify_starts_resume(void);
void gc_verify_starts_eager(int on);
void gc_verify_starts_end(void);
/* Set by a free of a mature object outside a collection (a growth's freed
 * buffer, a trim), under AVANT_GC_VERIFY: the incremental checks rebuild
 * their record (avant_gc_verify.c). */
extern int gc_verify_rebase;
int gc_quarantine_block(Block *b);
void gc_quarantine_release(void);
void gc_verify_held_lines(void);
void gc_verify_hold_pages(Block *b, uint32_t i, int lo, int hi);
uint64_t gc_verify_marks_clean(void);
void gc_quarantine_seal(void);
int gc_quarantine_run(AvantHeader *h);
void gc_quarantine_drop_seal(AvantHeader *h, int drop);
/* Whether a root of this thread names an address inside PAYLOAD's object
 * (avant_gc_los.c). */
int gc_rooted(void *payload);
void gc_large_give_held(AvantHeader *h);

/* avant_gc_proof.c */
void gc_proof_log(void *obj, AvantHeader *h);
void gc_proof_break(GcProofWhy why);
void gc_proof_grow(GcProofWhy why);
void gc_proof_anchors_begin(void);
void gc_proof_anchor(void *start);
void gc_proof_anchors_end(void);
void gc_proof_anchors_forward(void);
void gc_proof_lines_save(void);
void gc_proof_lines_restore(void);
void gc_mark_sticky_holders(void);
void gc_verify_sticky_mark(void);
void gc_verify_marks_old(void);
void gc_verify_frames(void);
void gc_proof_full_begin(void);
void gc_proof_full_end(void);
GcProofWhy gc_proof_check(void);
void gc_proof_each_root(void (*fn)(void *word, void *ctx), void *ctx);
const char *gc_proof_why_name(GcProofWhy why);
/* The barrier's slow call, for an object OBJ (header H) that is in the
 * heap and not young, before the store it precedes: the first one since
 * the last full collection logs OBJ's references (gc_proof_log). Nothing
 * is logged once the proof is broken, except under AVANT_GC_VERIFY=1
 * (avant_gc_proof_logging, avant_gc.h). */
static inline void gc_proof_store(void *obj, AvantHeader *h) {
  if (__builtin_expect(avant_gc_proof_logging, 0) && !(h->flags & AVANT_FLAG_LOGGED)) {
    gc_proof_log(obj, h);
  }
}

/* avant_gc_verify.c: the proof's oracle. */
void gc_verify_proof(int full, int holds);
void gc_verify_proof_rebase(void);
void gc_verify_proof_gone(AvantHeader *h);
void gc_verify_proof_logging(void *hp);

/* avant_gc_collect.c */
/* A collection: GC_YOUNG collects the young generation (S+ may
 * move young objects, so allow_move must be 1); GC_FULL marks and sweeps
 * the whole heap and, when allow_move is 1 and AVANT_GC_DEFRAG is on,
 * evacuates sparse mature blocks (defragmentation). A caller whose C
 * frames may hold references the collector cannot rewrite passes 0. */
typedef enum GcKind { GC_YOUNG, GC_FULL } GcKind;
/* Why a collection runs (ctr.why counts the full ones): the young
 * budget, the full-collection trigger (by promotion or by mature
 * allocation, decided from promoted_since_full), the heap limit, the
 * HTTP boundary (avant_gc_heap_goal_collect), an explicit request, or a
 * stress point. */
typedef enum GcWhy {
  GC_WHY_BUDGET,
  GC_WHY_TRIGGER,
  GC_WHY_LIMIT,
  GC_WHY_HEAP_GOAL,
  GC_WHY_EXPLICIT,
  GC_WHY_STRESS
} GcWhy;
void gc_collect(GcKind kind, int allow_move, GcWhy why);
void gc_limit_collect_pending(void);
void gc_region_limit_check(uint64_t bytes);
void gc_maybe_collect(void);
void gc_maybe_collect_large(uint64_t need, int already_collected);
int gc_finalizers_has_pending(void);
void gc_finalizers_run_pending(void);
void gc_stress_point(void);
void gc_init_slow(void);
void gc_verify_exit_run(void (*check)(void));

/* avant_gc_stats.c */
void gc_print_stats(void);
void gc_root_ctr_leave(void);
GcRootCounters gc_root_ctr_sum(void);

/* avant_gc_roots.c */
extern atomic_int g_avant_shared;

/* avant_gc_safepoint.c: the
 * request flag generated code polls, the stop-the-world handshake, the
 * thread states. gc_stop_world returns 1 when this thread holds the
 * request and every other registered thread is at a safepoint or native,
 * 0 when another thread was collecting and this one waited at a
 * safepoint until it was done (the caller holds no runtime lock; rule
 * 1). gc_resume_world clears the request. gc_safepoint_slow stops the
 * calling thread while a request is raised (a no-op inside its own no-GC
 * region or while it collects). gc_lock takes a lock at a collecting call
 * (native while it waits, rule 2); gc_cond_wait waits natively. */
extern atomic_int avant_gc_requested;
int gc_stop_world(void);
/* The exit-time check's forms: a lock and a stop that wait at most MS
 * milliseconds for the collector's mutexes (gc_lock_bounded: 1 when held;
 * gc_stop_world_bounded: -1 when the handshake's mutex was not had). */
int gc_lock_bounded(pthread_mutex_t *m, int ms);
int gc_stop_world_bounded(int ms);
int gc_stop_world_held(void);
void gc_resume_world(void);
void gc_safepoint_slow(void);
void gc_thread_registered(int foreign);
void gc_thread_unregistering(void);
int gc_is_local_pinned(void *payload);
int gc_is_any_thread_local_pinned(void *payload);
void gc_local_pins_materialize(void);
void gc_local_pins_dematerialize(void);
void gc_thread_exiting(void);
void gc_lock(pthread_mutex_t *m);
void gc_cond_wait(pthread_cond_t *cv, pthread_mutex_t *m);
/* The chaos build (runtime/build.sh's chaos instrumentation, AVANT_CHAOS):
 * GC_CHAOS(W) calls avant_chaos_point (the task runtime defines it in that
 * build), which may yield or sleep, at each step of the safepoint
 * handshake where another thread's timing matters, so the windows
 * between the steps are widened at random. W names the place, in
 * avant_gc_safepoint.c: the requester after it raises the flag (16), before
 * each wait for a thread (17; 30 in the verifier's wait), after the held
 * handshake raises it (18); the poll's slow path before it parks (19) and
 * after it wakes (20), as a thread that met another's request in
 * gc_stop_world (31); native_begin before and after its state store (21,
 * 22); native_end before and after its store of running (23, 24) and after
 * it wakes from a collection (25); registration before it takes the lock
 * (26) and once it is in the list (27); unregistration before the lock
 * (28) and once it has left the list (29). In every other build it is
 * nothing. */
#ifdef AVANT_CHAOS
void avant_chaos_point(int where);
#define GC_CHAOS(w) avant_chaos_point(w)
#else
#define GC_CHAOS(w) ((void)0)
#endif
static inline void gc_safepoint(void) {
  if (__builtin_expect(atomic_load_explicit(&avant_gc_requested, memory_order_acquire) != 0, 0)) {
    gc_safepoint_slow();
  }
}

/* Small helpers every unit inlines (static inline: one copy per unit,
 * no symbol), moved from avant_rt.c unchanged. */

static inline size_t align_up(size_t n) {
  return (n + (ALIGN - 1)) & ~(size_t)(ALIGN - 1);
}

/* The program is shared (a second thread registered): barriers remember
 * into the thread's buffer and change header flags atomically, and
 * allocation uses hole accounting (the name is from when
 * a shared program's barriers took rem_mu). */
static inline int rem_locked(void) {
  return atomic_load_explicit(&g_avant_shared, memory_order_acquire) != 0;
}

static inline size_t hash_ptr(void *p) {
  uintptr_t x = (uintptr_t)p;
  x ^= x >> 16;
  x *= (uintptr_t)0x9e3779b97f4a7c15ULL;
  return (size_t)x;
}

/* O(1) lookups. An address is in the committed
 * heap iff its offset from gc_heap.base is below gc_heap.committed (an
 * address below the base wraps to a large offset); its chunk, block and
 * line are that offset shifted. block_of answers only for a block in
 * use, as the block hash it replaced did. */
/* The committed size as code that may run beside another thread's
 * allocation reads it. It only grows (commit_new_chunk, under the heap's
 * lock, after the chunk's data and side slices are committed), stored
 * with release order there and read here with acquire order: a thread
 * that sees a bound sees every side table of the chunks below it
 * committed, so a lookup that passes the compare reads committed memory.
 * A stale (smaller) bound is harmless: an address in a chunk committed
 * since reaches another thread only after its object was allocated,
 * published through the runtime's synchronization (a spawn's captures, a
 * channel, a mutex, a join), each an order that also carries the bound.
 * On x86-64 the load is the plain load it was; a collection, which runs
 * with every other thread stopped, may read the field plainly. */
static inline uint64_t gc_committed(void) {
  return __atomic_load_n(&gc_heap.committed, __ATOMIC_ACQUIRE);
}

static inline int heap_offset(const void *p, uintptr_t *off) {
  *off = (uintptr_t)p - (uintptr_t)gc_heap.base;
  return *off < gc_heap.committed;
}

/* heap_offset for code a mutator runs while other threads allocate (the
 * lookups the barriers, pins and C's questions make). */
static inline int heap_offset_mt(const void *p, uintptr_t *off) {
  *off = (uintptr_t)p - (uintptr_t)gc_heap.base;
  return *off < gc_committed();
}

static inline GcChunk *chunk_of(const void *p) {
  uintptr_t off;
  return heap_offset(p, &off) ? &gc_heap.chunks[off >> CHUNK_SHIFT] : NULL;
}

static inline Block *block_of(const void *p) {
  uintptr_t off;
  Block *b;
  if (!heap_offset(p, &off)) {
    return NULL;
  }
  b = &gc_heap.blocks[off >> BLOCK_SHIFT];
  return b->in_use ? b : NULL;
}

static inline uint8_t *line_mark_of(const void *p) {
  uintptr_t off;
  return heap_offset(p, &off) ? &gc_heap.lines[off >> LINE_SHIFT] : NULL;
}

/* The start words beside running mutators. A barrier, a pin or a
 * lookup of one thread reads a block's start word (gc_is_heap_payload,
 * gc_object_payload) while the thread that allocates in that block sets
 * the bits of its new objects in the same word: each read and each write
 * a mutator can make while other threads run is a relaxed atomic access,
 * the same instructions on x86-64 (clang folds the relaxed load, or and
 * store into the one `or` to memory a plain `|=` was). A word has one
 * writer at a time, so the load and the store need not be one atomic
 * read-modify-write: a young block's bits are set by the thread whose
 * cursor took its hole (no other thread's young allocation takes a young
 * block, and the 64 words of a block are that block's alone), the
 * mature cursor's block and a large-object chunk's words under the world
 * lock, and every word by a collection while every other thread is
 * stopped; a change of writer passes through the lock or the handshake,
 * which orders the words' earlier values before it. A reader asks the
 * bit of an object it holds, which was set before the object reached it
 * (its allocation, then the synchronization that published it), and no
 * writer clears a live object's bit outside a collection: whichever of
 * the word's values it reads, that bit is set. A collection reads and
 * writes the words plainly (set_start, start_bit_at, start_bit_set);
 * the _mt forms are the mutators'. */
static inline uint64_t start_word(const uint64_t *w) {
  return __atomic_load_n(w, __ATOMIC_RELAXED);
}

static inline void start_word_put(uint64_t *w, uint64_t v) {
  __atomic_store_n(w, v, __ATOMIC_RELAXED);
}

/* A collection's own (every other thread stopped). */
static inline void set_start(Block *b, size_t off) {
  size_t bit = off / 8;
  b->start[bit / 64] |= 1ULL << (bit % 64);
}

/* An allocation's, beside other threads. */
static inline void set_start_mt(Block *b, size_t off) {
  size_t bit = off / 8;
  uint64_t *w = &b->start[bit / 64];
  start_word_put(w, start_word(w) | (1ULL << (bit % 64)));
}

static inline void clear_starts_mt(Block *b, size_t off, size_t n) {
  size_t i;
  for (i = 0; i < n; i += 8) {
    size_t bit = (off + i) / 8;
    uint64_t *w = &b->start[bit / 64];
    start_word_put(w, start_word(w) & ~(1ULL << (bit % 64)));
  }
}

static inline int line_live(const Block *b, int i) {
  return b->line_mark[i] == gc_heap.line_epoch;
}

/* Line marks read a word (eight lines) at a time (shared by the young
 * and full sweeps): the epoch replicated into every byte, the high
 * bit of every byte of MARKS equal to it (exact: no borrow crosses a
 * byte). A block's live lines are those bits counted: each word's as 0
 * or 1 per byte, added byte-wise over the block's sixteen words and the
 * bytes summed by one multiply (gc_block_live_lines, gc_sweep_block_lines;
 * no popcount instruction is assumed: without -mpopcnt
 * __builtin_popcountll is a library call). */
#define LINE_WORDS (LINES_PER_BLOCK / 8)
static inline uint64_t line_epoch8(void) {
  return 0x0101010101010101ULL * (uint64_t)gc_heap.line_epoch;
}

static inline uint64_t live_bytes_mask(uint64_t marks, uint64_t epoch8) {
  uint64_t x = marks ^ epoch8;
  uint64_t t = (x & 0x7f7f7f7f7f7f7f7fULL) + 0x7f7f7f7f7f7f7f7fULL;
  return ~(t | x | 0x7f7f7f7f7f7f7f7fULL);
}

static inline void mark_lines(Block *b, size_t off, size_t total) {
  size_t start = off / LINE_SIZE;
  size_t end = (off + total - 1) / LINE_SIZE;
  size_t i;
  for (i = start; i <= end && i < LINES_PER_BLOCK; i++) {
    b->line_mark[i] = gc_heap.line_epoch;
  }
}

/* Is the object at START (its block B, or its large header OL, as
 * gc_object_payload gives them) young? A young object lies in any block,
 * among mature ones, and only its YOUNG flag says so (under E, since
 * deleted, a block's space said so). */
static inline int gc_young_at(void *start, const Block *b, const AvantHeader *ol) {
  (void)b;
  (void)ol;
  return (avant_header(start)->flags & AVANT_FLAG_YOUNG) != 0;
}

/* S_INLINE_HOLES: 1 (the
 * default), the inline allocation path runs in holes of recycled blocks
 * as in whole free blocks: the slow path sets avant_gc_bump and publishes
 * the limit at the hole's end (the generated code needs nothing else),
 * and the hole's start bits are clear (the sweeps clear the lines they
 * free). 0 publishes the inline path only in whole
 * blocks; holes are then filled through the C path (kept for a
 * measurement). */
#ifndef S_INLINE_HOLES
#define S_INLINE_HOLES 1
#endif

/* The full collection's mark:
 * one bit per 8-byte granule in the side table gc_heap.marks, at the granule
 * of the object's header (the same index as its start bit), cleared per
 * chunk by gc_clear_side_marks when a full collection starts. Every
 * object, large ones included, lies in the reservation. The header's
 * MARKED bit is the young collection's alone ("traced this cycle"), and
 * every MARKED a young collection sets is cleared when it ends (the
 * noted list, avant_gc_sticky.c). */
static inline int full_marked(const AvantHeader *h) {
  uint64_t g = (uint64_t)((uintptr_t)h - (uintptr_t)gc_heap.base) >> 3;
  return (int)((gc_heap.marks[g >> 6] >> (g & 63)) & 1ULL);
}

static inline void full_set_mark(AvantHeader *h) {
  uint64_t g = (uint64_t)((uintptr_t)h - (uintptr_t)gc_heap.base) >> 3;
  gc_heap.marks[g >> 6] |= 1ULL << (g & 63);
}

/* Start bits by address, for any chunk (large objects' headers have one
 * too). */
static inline uint64_t granule_of(const void *p) {
  return (uint64_t)((uintptr_t)p - (uintptr_t)gc_heap.base) >> 3;
}

static inline int start_bit_at(const void *p) {
  uint64_t g = granule_of(p);
  return (int)((gc_heap.starts[g >> 6] >> (g & 63)) & 1ULL);
}

static inline int start_bit_at_mt(const void *p) {
  uint64_t g = granule_of(p);
  return (int)((start_word(&gc_heap.starts[g >> 6]) >> (g & 63)) & 1ULL);
}

/* gc_object_payload with its common case in line: P is the exact start of an
 * object in a small-object block in
 * use, as nearly every traced field and root is. The tests are
 * gc_is_heap_payload's own, in its order (8-aligned, the header inside
 * the committed range, its start bit, the chunk's kind, the block in
 * use), so the answer is the same; any other address (inside an object,
 * a large object's, a static object's, outside the heap) takes the
 * function. Before, every traced reference paid two calls for this
 * (gc_object_payload, then gc_is_heap_payload inside it). */
static inline void *gc_object_payload_fast(void *p, Block **ob, AvantHeader **ol) {
  uintptr_t off = (uintptr_t)p - (uintptr_t)gc_heap.base - sizeof(AvantHeader);
  if (!p) {
    return NULL;
  }
  if (!((uintptr_t)p & (ALIGN - 1)) && off < gc_heap.committed) {
    uint64_t g = off >> 3;
    if ((gc_heap.starts[g >> 6] >> (g & 63)) & 1ULL) {
      if (gc_heap.chunks[off >> CHUNK_SHIFT].kind == CHUNK_SMALL) {
        Block *b = &gc_heap.blocks[off >> BLOCK_SHIFT];
        if (b->in_use) {
          if (ob) {
            *ob = b;
          }
          if (ol) {
            *ol = NULL;
          }
          return p;
        }
      }
    }
  }
  return gc_object_payload(p, ob, ol);
}

/* The object a reference-typed field's word P names, by the field rule
 * (the top of this file): NULL when P is null or outside
 * the committed heap (a static object), else P, the exact start of a live
 * object, with *OB its block (a small object) or *OL its header (a large
 * one, which the header's LARGE flag tells: gc_los_alloc sets it on every
 * large object and nothing else does). One compare serves null, static
 * and foreign addresses: the header's offset from gc_heap.base wraps to a
 * value above any committed size for all three. No start bit, chunk kind
 * or block-in-use test is made: a field of an object a trace reads names
 * a live object's start (an object in a block out of use or in freed
 * lines is named by no field a trace reads; AVANT_GC_VERIFY's
 * lost-reference check says so before every collection). Root slots, pins
 * and the keep list never come here (gc_object_payload: they may name the
 * inside of an object). */
static inline void *gc_field_object(void *p, Block **ob, AvantHeader **ol) {
  uintptr_t off = (uintptr_t)p - (uintptr_t)gc_heap.base - sizeof(AvantHeader);
  AvantHeader *h;
  if (off >= gc_heap.committed) {
    return NULL;
  }
  h = (AvantHeader *)((uint8_t *)p - sizeof(AvantHeader));
  if (h->flags & AVANT_FLAG_LARGE) {
    *ob = NULL;
    *ol = h;
  } else {
    *ob = &gc_heap.blocks[off >> BLOCK_SHIFT];
    *ol = NULL;
  }
  return p;
}

static inline void start_bit_set(const void *p, int on) {
  uint64_t g = granule_of(p);
  if (on) {
    gc_heap.starts[g >> 6] |= 1ULL << (g & 63);
  } else {
    gc_heap.starts[g >> 6] &= ~(1ULL << (g & 63));
  }
}

/* start_bit_set for a large object's allocation, beside other threads. */
static inline void start_bit_set_mt(const void *p) {
  uint64_t g = granule_of(p);
  uint64_t *w = &gc_heap.starts[g >> 6];
  start_word_put(w, start_word(w) | (1ULL << (g & 63)));
}

static inline uint8_t *chunk_base(uint64_t c) {
  return gc_heap.base + (c << CHUNK_SHIFT);
}

/* A carded object (card marking): a large pointer
 * buffer, or a large element buffer whose element holds a reference
 * (TYPE_REFS_CARD). The pointer buffer is asked first, by its id, so
 * that its paths (the slot barrier's above all) read no table. */
static inline int gc_carded(const AvantHeader *h) {
  return (h->flags & AVANT_FLAG_LARGE) &&
         (h->type_id == AVANT_TYPE_PTRS || (gc_heap.refs[h->type_id] & TYPE_REFS_CARD));
}

static inline uint64_t gc_card_index(const void *a) {
  return (uint64_t)((uintptr_t)a - (uintptr_t)gc_heap.base) >> CARD_SHIFT;
}

/* A mutator's mark of card C: a relaxed atomic byte store. Threads mark
 * cards of one buffer without a common lock (the bodies of a .parallel
 * store their results into one large buffer, and two slots within
 * CARD_SIZE bytes share a card), so a plain store beside another thread's is a
 * data race by C's rules, though both write 1; the relaxed store is the
 * same one-byte move on x86-64. Only a collection clears a card or reads
 * one, with every other thread stopped, so no order is needed. */
static inline void gc_card_mark(uint64_t c) {
  if (__builtin_expect(__atomic_load_n(&gc_heap.cards[c], __ATOMIC_RELAXED) == 0, 0)) {
    __atomic_store_n(&gc_heap.cards[c], (uint8_t)1, __ATOMIC_RELAXED);
  }
}

/* Visit the reference slots of carded payload P that lie in its marked
 * cards, as `void **SLOT`, each once (cards partition addresses; a run
 * of eight clear cards is skipped at once), running CARD once for each
 * marked card before its slots (ecs_c_ is the card's index there, and
 * a marked card with no reference slot still runs it). A pointer
 * buffer's slots are every word of the card; an element buffer's are
 * the words its element's bitmap names (EACH_REF_SLOT_WALK's reading:
 * whole elements only, a bit below the stride), found from the element
 * holding the card's first byte (one division per marked card). BODY
 * and CARD must not use break or continue. */
#define EACH_CARD_SLOT_AT(P, SLOT, CARD, BODY)                                      \
  do {                                                                              \
    uint8_t *ecs_lo_ = (uint8_t *)(P);                                              \
    const AvantHeader *ecs_h_ = avant_header(ecs_lo_);                              \
    uint8_t *ecs_hi_ = ecs_lo_ + ecs_h_->size;                                      \
    uint64_t ecs_c_ = gc_card_index(ecs_lo_);                                       \
    uint64_t ecs_e_ = gc_card_index(ecs_hi_ - 1) + 1;                               \
    const TypeMap *ecs_m_ = ecs_h_->type_id == AVANT_TYPE_PTRS ? NULL : &gc_heap.types[ecs_h_->type_id]; \
    size_t ecs_sb_ = ecs_m_ ? (size_t)ecs_m_->stride * sizeof(void *) : 0;          \
    uint8_t *ecs_we_ = ecs_m_ ? ecs_lo_ + ((size_t)ecs_h_->size / ecs_sb_) * ecs_sb_ : ecs_hi_; \
    while (ecs_c_ < ecs_e_) {                                                       \
      if ((ecs_c_ & 7) == 0 && ecs_c_ + 8 <= ecs_e_ &&                              \
          *(const uint64_t *)(gc_heap.cards + ecs_c_) == 0) {                       \
        ecs_c_ += 8;                                                                \
        continue;                                                                   \
      }                                                                             \
      if (gc_heap.cards[ecs_c_]) {                                                  \
        uint8_t *ecs_a_ = gc_heap.base + (ecs_c_ << CARD_SHIFT);                    \
        uint8_t *ecs_b_ = ecs_a_ + CARD_SIZE;                                       \
        void **SLOT;                                                                \
        if (ecs_a_ < ecs_lo_) {                                                     \
          ecs_a_ = ecs_lo_;                                                         \
        }                                                                           \
        if (ecs_b_ > ecs_we_) {                                                     \
          ecs_b_ = ecs_we_;                                                         \
        }                                                                           \
        CARD                                                                        \
        if (!ecs_m_) {                                                              \
          for (SLOT = (void **)ecs_a_; SLOT < (void **)ecs_b_; SLOT++) {            \
            BODY                                                                    \
          }                                                                         \
        } else if (ecs_a_ < ecs_b_) {                                               \
          uint8_t *ecs_el_ = ecs_lo_ + ((size_t)(ecs_a_ - ecs_lo_) / ecs_sb_) * ecs_sb_; \
          for (; ecs_el_ < ecs_b_; ecs_el_ += ecs_sb_) {                            \
            uint32_t ecs_k_;                                                        \
            for (ecs_k_ = 0; ecs_k_ < ecs_m_->nchunks; ecs_k_++) {                  \
              uint64_t ecs_w_ = ecs_m_->words[ecs_k_];                              \
              while (ecs_w_) {                                                      \
                size_t ecs_i_ = (size_t)ecs_k_ * 64 + (size_t)__builtin_ctzll(ecs_w_); \
                ecs_w_ &= ecs_w_ - 1;                                               \
                if (ecs_i_ < ecs_m_->stride) {                                      \
                  SLOT = (void **)ecs_el_ + ecs_i_;                                 \
                  if ((uint8_t *)SLOT >= ecs_a_ && (uint8_t *)SLOT < ecs_b_) {      \
                    BODY                                                            \
                  }                                                                 \
                }                                                                   \
              }                                                                     \
            }                                                                       \
          }                                                                         \
        }                                                                           \
      }                                                                             \
      ecs_c_++;                                                                     \
    }                                                                               \
  } while (0)

#define EACH_CARD_SLOT(P, SLOT, BODY) EACH_CARD_SLOT_AT(P, SLOT, , BODY)

/* Clear every card of carded payload P. */
static inline void gc_cards_clear(void *p) {
  uint64_t c0 = gc_card_index(p);
  uint64_t c1 = gc_card_index((uint8_t *)p + avant_header(p)->size - 1);
  memset(gc_heap.cards + c0, 0, (size_t)(c1 - c0 + 1));
}

static inline void *payload_of(AvantHeader *h) {
  return (void *)(h + 1);
}

/* Forwarding in the header: a moved
 * object's old header keeps its flags word (FORWARDED set) and holds
 * the new payload address in the 48 bits of size and type id, which the
 * old copy no longer needs (heap addresses are below 2^48,
 * gc_heap_reserve). Nothing reads an old copy's size or type after the
 * move: an exact start resolves to its forward (gc_forward_of), an
 * interior address is bounded through it (gc_obj_total_any), the
 * verifier reads the moved copy, and no walk visits a moved object
 * (from-space blocks are released whole; the blocks a young collection
 * keeps for pinned survivors keep only those survivors' start bits; a
 * defragmentation stopped mid-block clears the moved objects' bits).
 * It replaces the side forwarding table (fwd_put/fwd_get, an open
 * addressing hash cleared whole at every collection). The flags stay
 * readable, so the barrier's inline test and avant_is_young are
 * unchanged; the generated code never reads a moved object. */
static inline void gc_set_forward(AvantHeader *h, void *to) {
  uint64_t a = (uint64_t)(uintptr_t)to;
  h->size = (uint32_t)a;
  h->type_id = (uint16_t)(a >> 32);
  h->flags = (uint16_t)(h->flags | AVANT_FLAG_FORWARDED);
}

static inline void *gc_forward_of(const AvantHeader *h) {
  return (void *)(uintptr_t)((uint64_t)h->size | ((uint64_t)h->type_id << 32));
}

/* The forward of payload P when P is a moved object's start, else NULL. */
static inline void *gc_forwarded(void *p) {
  const AvantHeader *h = avant_header(p);
  return (h->flags & AVANT_FLAG_FORWARDED) ? gc_forward_of(h) : NULL;
}

/* An object's size with its header, read through the forward for a
 * moved object (whose own size field holds the address). */
static inline size_t gc_obj_total_any(const AvantHeader *h) {
  if (h->flags & AVANT_FLAG_FORWARDED) {
    return align_up(sizeof(AvantHeader) + (size_t)avant_header(gc_forward_of(h))->size);
  }
  return align_up(sizeof(AvantHeader) + (size_t)h->size);
}

static inline void gc_large_iter_init(LargeIter *it) {
  it->c = 0;
  it->p = 0;
}

/* The collector initializes on first use. The check is inline so the
 * hot entry points (avant_gc_enter, avant_alloc) keep the one-load test
 * they had when the whole collector was one unit; gc_init_slow reads the
 * environment once (avant_gc_collect.c). */
static inline void gc_init(void) {
  if (!gc_heap.inited) {
    gc_init_slow();
  }
}

/* The single mutator's inline allocations since its last sync are
 * counted and its block's record brought up to its cursor
 * (GcThread.mark, gc_alloc_sync_slow in
 * avant_gc_alloc.c). Every runtime entry that reads a counter the inline
 * path used to keep (avant_g_stats.allocated_bytes, avant_since_gc,
 * avant_nursery_held, avant_inline_allocs), reads Block.bump, moves the
 * thread's cursor or looks an address up by the start bits calls it
 * first. Two loads and a compare when there is nothing to count. */
static inline void gc_alloc_sync(void) {
  uint8_t *m = gc_thread.mark;
  if (m && m != avant_gc_bump) {
    gc_alloc_sync_slow();
  }
}

/* Before block B's start bits are read to find an object (the lookups
 * of avant_gc_heap.c, gc_foreach_block_object): the start bits of the
 * objects the inline path allocated in B are set now if they are not
 * (late start bits; gc_lazy_build_block). */
static inline void gc_lazy_touch(Block *b) {
  gc_alloc_sync();
  if (__builtin_expect(gc_heap.lazy_open != 0, 0)) {
    gc_lazy_build_block(b);
  }
}

/* The thread-locals generated code reads in its hot loops are
 * thread-local common symbols, defined in avant_gc_alloc.c (where their
 * placement is explained); the runtime's own accesses are local-exec, as
 * an executable's are, not the initial-exec of a common symbol. */
extern __thread uint8_t *avant_gc_bump __attribute__((tls_model("local-exec")));
extern __thread uint8_t *avant_gc_limit __attribute__((tls_model("local-exec")));
extern __thread uint8_t *avant_gc_limit_mt __attribute__((tls_model("local-exec")));
extern __thread uint8_t *avant_gc_base __attribute__((tls_model("local-exec")));
extern __thread uint64_t *avant_gc_starts __attribute__((tls_model("local-exec")));
extern __thread AvantGcFrame *avant_gc_top __attribute__((tls_model("local-exec")));

#endif
