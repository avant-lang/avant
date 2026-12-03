#define _GNU_SOURCE
#define _DEFAULT_SOURCE

#include "avant_gc_internal.h"

#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <time.h>
#include <execinfo.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

/* AVANT_GC_VERIFY (moved from avant_rt.c): independent
 * checks after a young collection's trace and copy (gc_verify_sticky: no
 * reachable young object left unpromoted, no reachable line about to be
 * freed, no reference to a moved object's old copy), before every young
 * collection (gc_verify_remembered: the generational invariant, R1' and,
 * for records, the invariant itself: yholders_check), at
 * every collection's start (gc_verify_no_stale_marks) and after a
 * defragmenting full collection (no reference to a block being freed).
 * Diagnostics only: they print and never change the heap. Under
 * soft-dirty tracking a young collection's checks
 * examine only what the kernel reports written and what the verifier's
 * own record names, and fall back to the whole checks whenever they
 * cannot prove those silent (below). (E's checks
 * after its young copy, gc_verify_young_copy with its stale, lost and
 * untraced reports, went with E.) */

/* The verifier's own marks: "traced by this check"
 * (vb_seen, the header's VSEEN until then) and "named by R1' this cycle"
 * (vb_named, the header's MARKED until then), one bit per 8-byte granule
 * of the committed heap at the object's header, like the full
 * collection's side marks. So the verifier writes no heap page, and the
 * kernel's soft-dirty record of the heap holds the program's and the
 * collector's writes alone: the incremental checks below rest on it. An
 * object outside the heap (the static image) keeps the header bit. Every
 * bit is cleared when its check ends (the noted lists), as before. */
static uint64_t *vb_seen;
static uint64_t *vb_named;
/* What the last whole T reached, and what incremental Ts visited since
 * (vr_valid, the incremental checks below). */
static uint64_t *vb_reach;
static int vr_valid;
static size_t vb_words;
/* The side bits are used from the first soft-dirty clear on (vb_side);
 * until then no page record is read, and the header bits, which cost
 * nothing more than the header the check reads anyway, serve as before
 * (measured when they were tuned: the side bits cost the compiler's dump under
 * VERIFY, 55 whole verifications, 5% more time). Every bit is clear between
 * checks, so the switch happens between two checks. */
static int vb_side;

static void vb_ensure(void) {
  size_t words = (size_t)(((gc_heap.committed >> 3) + 63) / 64);
  if (words > vb_words) {
    vb_seen = gc_xrealloc(vb_seen, words * sizeof(uint64_t));
    vb_named = gc_xrealloc(vb_named, words * sizeof(uint64_t));
    vb_reach = gc_xrealloc(vb_reach, words * sizeof(uint64_t));
    memset(vb_seen + vb_words, 0, (words - vb_words) * sizeof(uint64_t));
    memset(vb_named + vb_words, 0, (words - vb_words) * sizeof(uint64_t));
    memset(vb_reach + vb_words, 0, (words - vb_words) * sizeof(uint64_t));
    vb_words = words;
  }
}

/* Sets START's bit in BITS (FLAG in its header outside the heap); 1 when
 * it was clear. */
static inline __attribute__((always_inline)) int vb_set(uint64_t *bits, void *start, uint16_t flag) {
  AvantHeader *h = avant_header(start);
  uintptr_t off;
  if (vb_side && heap_offset(h, &off)) {
    uint64_t g = (uint64_t)off >> 3;
    uint64_t m = 1ULL << (g & 63);
    if (bits[g >> 6] & m) {
      return 0;
    }
    bits[g >> 6] |= m;
    return 1;
  }
  if (h->flags & flag) {
    return 0;
  }
  h->flags |= flag;
  return 1;
}

static inline int vb_test(const uint64_t *bits, void *start, uint16_t flag) {
  AvantHeader *h = avant_header(start);
  uintptr_t off;
  if (vb_side && heap_offset(h, &off)) {
    uint64_t g = (uint64_t)off >> 3;
    return (int)((bits[g >> 6] >> (g & 63)) & 1ULL);
  }
  return (h->flags & flag) != 0;
}

static inline void vb_clear(uint64_t *bits, void *start, uint16_t flag) {
  AvantHeader *h = avant_header(start);
  uintptr_t off;
  if (vb_side && heap_offset(h, &off)) {
    uint64_t g = (uint64_t)off >> 3;
    bits[g >> 6] &= ~(1ULL << (g & 63));
  } else {
    h->flags &= (uint16_t)~flag;
  }
}

/* The verifier's lookups, with their common case in line. Every word the
 * checks examine is classified by the general lookup (gc_is_heap_payload,
 * gc_object_payload, avant_gc_heap.c): that judgement is what the checks
 * rest on, and it is kept for every word. Nearly every word is the exact
 * start of an object in a small-object block in use, and for such a word
 * the general lookup's answer comes from its first tests alone, in this
 * order: the word is 8-aligned, the header right before it lies inside
 * the committed range, the header's granule has its start bit, the chunk
 * is a small-object chunk and the block is in use. v_small_start makes
 * those same tests on the same tables and nothing else; when all pass,
 * gc_is_heap_payload would return 1 with that block (and no large header)
 * and gc_object_payload would return the word itself, which is what the
 * forms below return. The other common word, null or an address outside
 * the heap (a static object), fails both of the general lookup's range
 * tests, the header's and the address's, and it finds nothing: so do the
 * forms below. When any other test fails the general function runs and
 * answers, from its first test on (a clear start bit, a large or huge
 * chunk, an address inside an object: all go there). So every word gets
 * the general lookup's verdict, the same object, block and large header.
 *
 * The start bits read here are the ones the general lookup reads at the
 * same moment: during the verifier's passes before and after a young
 * collection's trace, the young blocks' words with the eager bits or-ed
 * in (gc_verify_starts_eager), so an object the inline path allocated has
 * its bit in both. The in-line form answers only when the bit is set; the
 * general lookup's one effect (late_start: a sync, and a block's late bits
 * built) comes only when the bit is clear, and then the general function
 * runs and makes it. The checks that use these forms run inside a
 * collection, every other thread stopped, so the plain loads here read
 * what the general function's relaxed and acquire loads read. */
static inline __attribute__((always_inline)) int v_small_start(const void *p, Block **ob) {
  uintptr_t d = (uintptr_t)p - (uintptr_t)gc_heap.base;
  uintptr_t off = d - sizeof(AvantHeader);
  uint64_t g;
  Block *b;
  if (off >= gc_heap.committed) {
    /* Null, a static or foreign address: neither the header's offset nor
     * the address itself lies in the committed range, so the general
     * lookup finds nothing (gc_is_heap_payload's range test, then
     * gc_object_payload's). An address in the heap's first granule goes
     * to the general lookup. */
    return d >= gc_heap.committed ? 0 : -1;
  }
  if ((uintptr_t)p & (ALIGN - 1)) {
    return -1;
  }
  g = off >> 3;
  if (!((gc_heap.starts[g >> 6] >> (g & 63)) & 1ULL) || gc_heap.chunks[off >> CHUNK_SHIFT].kind != CHUNK_SMALL) {
    return -1;
  }
  b = &gc_heap.blocks[off >> BLOCK_SHIFT];
  if (!b->in_use) {
    return -1;
  }
  *ob = b;
  return 1;
}

/* gc_object_payload (P, NULL, NULL). */
static inline __attribute__((always_inline)) void *v_object(void *p) {
  Block *b;
  int k = v_small_start(p, &b);
  if (k >= 0) {
    return k ? p : NULL;
  }
  return gc_object_payload(p, NULL, NULL);
}

/* gc_object_payload (P, OB, OL). */
static inline __attribute__((always_inline)) void *v_object_at(void *p, Block **ob, AvantHeader **ol) {
  Block *b;
  int k = v_small_start(p, &b);
  if (k > 0) {
    *ob = b;
    *ol = NULL;
    return p;
  }
  if (k == 0) {
    return NULL;
  }
  return gc_object_payload(p, ob, ol);
}

/* gc_is_heap_payload (P, OB, OL). */
static inline __attribute__((always_inline)) int v_heap_payload(void *p, Block **ob, AvantHeader **ol) {
  Block *b;
  int k = v_small_start(p, &b);
  if (k > 0) {
    if (ob) {
      *ob = b;
    }
    if (ol) {
      *ol = NULL;
    }
    return 1;
  }
  if (k == 0) {
    return 0;
  }
  return gc_is_heap_payload(p, ob, ol);
}

/* gc_work_push in line: the same list, growth and high-water mark. */
static inline __attribute__((always_inline)) void v_work_push(void *p) {
  if (__builtin_expect(gc_heap.work_n == gc_heap.work_cap, 0)) {
    gc_work_push(p);
    return;
  }
  gc_heap.work[gc_heap.work_n++] = p;
  if (gc_heap.work_n > gc_heap.work_hw) {
    gc_heap.work_hw = gc_heap.work_n;
  }
}

/* The lists of objects a check walks after its trace (the noted and the
 * named objects) touch each object's bit, in the side bitmap or in its
 * header, in the list's order, which is the trace's and not the heap's:
 * each one a likely cache miss. The walk asks for the word V_AHEAD items
 * ahead before it needs it. A prefetch reads nothing the program can see
 * and changes no answer (it never faults, on any address). */
#define V_AHEAD 8u

static inline void v_prefetch_bit(const uint64_t *bits, void *start) {
  uintptr_t off;
  const AvantHeader *h = avant_header(start);
  if (vb_side && heap_offset(h, &off)) {
    __builtin_prefetch(&bits[(off >> 3) >> 6], 1);
  } else {
    __builtin_prefetch(h, 1);
  }
}

/* START (an object's start, after any forward) is traced: flagged, noted
 * and pushed, unless this check traced it already. */
static inline __attribute__((always_inline)) void verify_visit(void *start) {
  if (!vb_set(vb_seen, start, AVANT_FLAG_VSEEN)) {
    return;
  }
  if (gc_heap.vnoted_n == gc_heap.vnoted_cap) {
    gc_heap.vnoted_cap = gc_heap.vnoted_cap ? gc_heap.vnoted_cap * 2 : 1024;
    gc_heap.vnoted = gc_xrealloc(gc_heap.vnoted, gc_heap.vnoted_cap * sizeof(void *));
  }
  gc_heap.vnoted[gc_heap.vnoted_n++] = start;
  v_work_push(start);
}

/* The trace of one reference P (one object lookup
 * per reference serves every check made on it; before, the lost, named,
 * stale and missing-barrier checks each looked the same field up again).
 * Returns the object P names (its start, before following a forward), or
 * NULL when P names no object. */
static inline __attribute__((always_inline)) void *verify_trace_r(void *p) {
  void *found = v_object(p);
  void *start = found;
  if (!start) {
    return NULL;
  }
  AvantHeader *h = avant_header(start);
  /* A moved object is reached through its copy: its own header holds the
   * forward, not a size or a type. */
  if (h->flags & AVANT_FLAG_FORWARDED) {
    start = gc_forward_of(h);
  }
  verify_visit(start);
  return found;
}

static void verify_trace(void *p) {
  (void)verify_trace_r(p);
}

/* The next object of the verifier's work stack; the one after it is
 * prefetched (its header and first fields are read next). */
static void *verify_pop(void) {
  void *p = gc_heap.work[--gc_heap.work_n];
  if (gc_heap.work_n) {
    __builtin_prefetch(avant_header(gc_heap.work[gc_heap.work_n - 1]));
  }
  return p;
}

/* The objects the check that just ran traced join vb_reach (FRESH: they
 * are all of it). */
static void vr_record(int fresh) {
  size_t i;
  if (!vb_side) {
    return;
  }
  if (fresh) {
    memset(vb_reach, 0, vb_words * sizeof(uint64_t));
    vr_valid = 1;
  }
  for (i = 0; vr_valid && i < gc_heap.vnoted_n; i++) {
    if (i + V_AHEAD < gc_heap.vnoted_n) {
      v_prefetch_bit(vb_reach, gc_heap.vnoted[i + V_AHEAD]);
    }
    (void)vb_set(vb_reach, gc_heap.vnoted[i], 0);
  }
}

static void verify_clear_traced(void) {
  size_t i;
  for (i = 0; i < gc_heap.vnoted_n; i++) {
    if (i + V_AHEAD < gc_heap.vnoted_n) {
      v_prefetch_bit(vb_seen, gc_heap.vnoted[i + V_AHEAD]);
    }
    vb_clear(vb_seen, gc_heap.vnoted[i], AVANT_FLAG_VSEEN);
  }
  gc_heap.vnoted_n = 0;
}

static void verify_tls_slot(void **slot) {
  verify_trace(*slot);
}

/* FN on every root slot the verifier starts from, in this order: every
 * thread's frame slots, the pins, the task roots, with REM the remembered
 * set's entries (T traces from them), and the runtime roots. */
static void verify_each_root(void (*fn)(void **), int rem) {
  ThreadReg *t;
  for (t = gc_heap.threads; t; t = t->next) {
    EACH_FRAME_SLOT(gc_thread_frames(t), slot, { fn(slot); });
  }
  for (PinEnt *p = gc_heap.pins; p; p = p->next) {
    fn(&p->payload);
  }
  EACH_TASK_ROOT(slot, fn(slot));
  for (uint32_t ri = 0; rem && ri < gc_heap.rem_n; ri++) {
    fn(&gc_heap.remset[ri]);
  }
  gc_each_runtime_root(fn);
}

/* Independent reachability, ignoring the collector's own tracing
 * gates: a holder counts as live when a root reaches it through any
 * field. This is what keeps the checker sensitive to a live holder the
 * young copy itself never traced, while staying
 * silent about dead mature objects, whose fields legitimately name
 * copied objects. The visited bit is VSEEN (the verifier's own);
 * verify_clear_traced resets it before gc_verify_young_copy returns. */
static uint64_t verify_stale_found(void *start, void *holder);

/* STALE (S+): count the fields of the reached objects that name a moved
 * object's old copy, as the trace reads them (verify_stale_found). */
static uint64_t verify_mark_reachable(int stale) {
  uint64_t bad = 0;
  (void)stale;
  verify_each_root(verify_tls_slot, 1);
  while (gc_heap.work_n) {
    void *p = verify_pop();
    if (stale) {
      EACH_REF_SLOT_WALK(p, slot, {
        void *st = verify_trace_r(*slot);
        if (st) {
          bad += verify_stale_found(st, p);
          if (st && (avant_header(st)->flags & AVANT_FLAG_FORWARDED)) {
            /* The holder's kind and the slot. */
            fprintf(stderr, "avant gc verify:   holder type %u size %u flags %#x, slot at +%ld\n",
                    (unsigned)avant_header(p)->type_id, (unsigned)avant_header(p)->size,
                    (unsigned)avant_header(p)->flags, (long)((char *)(void *)slot - (char *)p));
          }
        }
      });
      continue;
    }
    EACH_REF_SLOT_WALK(p, slot, { verify_trace(*slot); });
  }
  return bad;
}

/* AVANT_GC_VERIFY after an S young collection's trace, before its
 * sweep: independent reachability from the
 * roots and the remembered set (verify_mark_reachable, which ignores the
 * collector's own tracing rules), then for every object it reaches:
 * a block object must no longer be young (the collection promoted it in
 * place) and, in a young block, every line it covers must be marked live
 * at the current epoch, or the sweep is about to free it; a young large
 * object must be marked (gc_reclaim_young_large then promotes it, else it
 * is freed). Each report names the object; the count is
 * gc_heap.verify_untraced. */
/* S+: a reference the collection did not rewrite names a moved object's
 * old copy (its header holds the forward). */
static uint64_t verify_stale_start(void *start, const char *where, void *holder) {
  if (!start || !(avant_header(start)->flags & AVANT_FLAG_FORWARDED)) {
    return 0;
  }
  fprintf(stderr, "avant gc verify: stale %s reference holder=%p names moved object %p (now %p) coll=%llu\n",
          where, holder, start, gc_forward_of(avant_header(start)),
          (unsigned long long)avant_g_stats.collections);
  return 1;
}

static uint64_t verify_stale(void *p, const char *where, void *holder) {
  return verify_stale_start(v_object(p), where, holder);
}

static uint64_t verify_stale_found(void *start, void *holder) {
  return verify_stale_start(start, "field", holder);
}

static void verify_stale_tls(void **slot) {
  gc_heap.verify_untraced += verify_stale(*slot, "runtime root", (void *)slot);
}

/* T's checks of one reached object V: NULL, or what is wrong. */
static const char *sticky_why(void *v) {
  AvantHeader *h = avant_header(v);
  Block *b = NULL;
  AvantHeader *ol = NULL;
  if (!v_heap_payload(v, &b, &ol)) {
    return NULL;
  }
  if (ol) {
    return (h->flags & AVANT_FLAG_YOUNG) && !(h->flags & AVANT_FLAG_MARKED) ? "young large object not marked" : NULL;
  }
  if (h->flags & AVANT_FLAG_YOUNG) {
    /* S+'s aged survivors (YOUNG_AGE 2) stay young in survivor blocks,
     * with SURVIVED. */
    return (h->flags & AVANT_FLAG_SURVIVED) && (b->kept == SPLUS_SURV || b->kept == SPLUS_AGE_HERE) ? NULL
                                                                                                   : "young object not promoted";
  }
  if (b->young_hi) {
    size_t off = (size_t)((uint8_t *)h - b->base);
    size_t l;
    size_t end = (off + gc_obj_total(h) - 1) / LINE_SIZE;
    for (l = off / LINE_SIZE; l <= end && l < LINES_PER_BLOCK; l++) {
      if (!line_live(b, (int)l)) {
        return "line of a reachable object not live";
      }
    }
  }
  return NULL;
}

static void verify_sticky_whole(void) {
  size_t i;
  uint64_t bad = 0;
  vb_ensure();
  /* The fields of every reached object are checked for stale
   * references as the trace reads them (verify_mark_reachable). */
  bad += verify_mark_reachable(1);
  /* After S+'s copy and fix-up (before the old copies lose their start
   * bits): no root slot, runtime-held slot or field of a reachable object
   * may still name a moved object; verify_mark_reachable followed the
   * forwards, so the reachable objects are the copies. */
  {
    ThreadReg *t;
    for (t = gc_heap.threads; t; t = t->next) {
      EACH_FRAME(gc_thread_frames(t), f, {
        EACH_SLOT_OF(f, slot, {
          bad += verify_stale(*slot, "root", (void *)slot);
          /* A slot location inside a moved object. */
          bad += verify_stale((void *)slot, "root location", (void *)f);
        });
      });
    }
    gc_each_runtime_root(verify_stale_tls);
  }
  for (i = 0; i < gc_heap.vnoted_n; i++) {
    void *v = gc_heap.vnoted[i];
    AvantHeader *h = avant_header(v);
    const char *why;
    if (i + V_AHEAD < gc_heap.vnoted_n) {
      __builtin_prefetch(avant_header(gc_heap.vnoted[i + V_AHEAD]));
    }
    why = sticky_why(v);
    if (why) {
      if (bad++ < 32) {
        fprintf(stderr, "avant gc verify: %s: %p flags=0x%x type=%u size=%u coll=%llu\n", why, v,
                h->flags, (unsigned)h->type_id, (unsigned)h->size,
                (unsigned long long)avant_g_stats.collections);
      }
    }
  }
  if (bad > 32) {
    fprintf(stderr, "avant gc verify: %llu reachable objects in all at coll=%llu\n",
            (unsigned long long)bad, (unsigned long long)avant_g_stats.collections);
  }
  gc_heap.verify_untraced += bad;
  vr_record(1);
  verify_clear_traced();
}

/* The remembered-set check:
 * before a young collection traces, every field of a non-young object
 * that names a young object must belong to a remembered holder or to an
 * object the three-way rule R1' (avant_gc.h) names this cycle: a root (slot,
 * pin, runtime TLS slot), a field of a young object, or a field of a
 * remembered object. Those three are computed by a first pass over the
 * roots, the young objects and the remembered set. Only holders the
 * roots reach are checked: a dead object's fields are never read, and
 * may name a nursery address a new young object reuses. Reported as
 * "missing barrier: holder ... field ... names young ...": the next
 * young collection would neither scan that field nor update it, so the
 * young object is lost or the field dangles after the copy (reported at
 * the first collection after the bad store). The
 * five runtime builders that fill a born-mature buffer named by a young
 * array header are not reported: R1'(b) names the buffer.
 * A record is asked more: it must
 * be remembered even when R1' names it (yholders_check).
 * Visited is VSEEN (verify_trace), named is MARKED; both are clear
 * when a collection starts (gc_verify_no_stale_marks) and cleared here.
 * The named objects are gc_heap.rnamed; the reports are counted in
 * gc_heap.missing_barriers. */

/* The lost-reference check: a reference the program can still use that names
 * heap memory where no object lives. It replaces the conservative C-stack
 * cross-check (the words of the collecting thread's stack naming a block
 * defragmentation frees), which could not tell a live reference from a
 * dead copy and reported dead spills by the ten thousand once both
 * C-stack scans were off. Two halves:
 *   - precise (verify_lost): before every collection, every root slot,
 *     pin, runtime root and field of an object the roots reach must name
 *     a live object (its exact start or an interior address) or lie
 *     outside the heap: a value in the committed heap that resolves to
 *     no object names freed lines, a freed block, a freed large run or
 *     a returned chunk ("lost reference: ... names freed heap memory");
 *   - on use (gc_quarantine_*, below): the blocks a collection frees are
 *     kept out of use and PROT_NONE until the next collection begins, so
 *     a reference runtime C kept in a C local across a collecting call
 *     (an unrooted operand that S+ moved, a fresh buffer the collection
 *     freed) faults at its first read or write and is reported with the
 *     address and the collection that freed the block; the block is then
 *     opened again and the program goes on. A dead copy on the stack is
 *     never read, so it is never reported: the check is silent on a
 *     correct program by construction.
 * Diagnostics only: both report, neither repairs. Counted in
 * gc_heap.verify_lost. */
/* FOUND is gc_object_payload(P) (verify_trace_r's result). */
static uint64_t verify_lost_found(void *p, void *found, const char *where, void *holder) {
  uintptr_t off;
  if (!p || found || !heap_offset(p, &off)) {
    return 0;
  }
  if (gc_heap.verify_lost++ < 32) {
    fprintf(stderr,
            "avant gc verify: lost reference: %s %p names freed heap memory %p before coll=%llu\n",
            where, holder, p, (unsigned long long)avant_g_stats.collections);
  }
  return 1;
}

/* The field rule's check (the
 * rule is stated at the top of avant_gc_internal.h): FOUND is
 * gc_object_payload(P) for the word P of HOLDER's field SLOT. A field
 * that names the inside of an object breaks what the traces rely on (they
 * classify a field by the range test alone and read the header right
 * before the address), so it is not counted like the other reports: the
 * program stops here, before the collection that would misread it. A
 * field naming heap memory where no object lives is verify_lost_found's
 * report. Asked of every field the verifier reads before a collection:
 * every field of every object the roots reach and of every remembered
 * object (the whole checks; an incremental check counts a broken field as
 * a candidate, which runs the whole check). */
static inline int field_rule_broken(void *p, void *found) {
  return found && found != p;
}

static void verify_field_rule(void *p, void *found, void **slot, void *holder) {
  if (!field_rule_broken(p, found)) {
    return;
  }
  fprintf(stderr,
          "avant gc verify: field rule: holder %p (type %u size %u flags 0x%x) field %ld holds %p, an address "
          "inside object %p (type %u size %u) before coll=%llu\n",
          holder, (unsigned)avant_header(holder)->type_id, (unsigned)avant_header(holder)->size,
          (unsigned)avant_header(holder)->flags, (long)((uint8_t *)slot - (uint8_t *)holder), p, found,
          (unsigned)avant_header(found)->type_id, (unsigned)avant_header(found)->size,
          (unsigned long long)avant_g_stats.collections);
  gc_die("avant gc verify: a reference-typed field holds an address inside an object (the field rule)");
}

static void lost_root_slot(void **slot) {
  void *st = verify_trace_r(*slot);
  verify_lost_found(*slot, st, "root", (void *)slot);
}

/* Before a full collection (a young one runs the precise half inside
 * gc_verify_remembered's pass over the same roots and fields). */
void gc_verify_lost(void) {
  gc_verify_consts();
  vb_ensure();
  verify_each_root(lost_root_slot, 0);
  while (gc_heap.work_n) {
    void *p = verify_pop();
    EACH_REF_SLOT_WALK(p, slot, {
      void *st = verify_trace_r(*slot);
      verify_lost_found(*slot, st, "field of", p);
      verify_field_rule(*slot, st, slot, p);
    });
  }
  verify_clear_traced();
}

static int verify_young_at(void *start, Block *b, AvantHeader *ol) {
  return gc_young_at(start, b, ol);
}

static int verify_names_young(void *p, void **out) {
  Block *b = NULL;
  AvantHeader *ol = NULL;
  void *start = v_object_at(p, &b, &ol);
  *out = start;
  return start && verify_young_at(start, b, ol);
}

/* START is the object a reference names (gc_object_payload's result). */
static void rem_named_found(void *start) {
  if (!start || verify_young_at(start, NULL, NULL)) {
    return;
  }
  if (!vb_set(vb_named, start, AVANT_FLAG_MARKED)) {
    return;
  }
  if (gc_heap.rnamed_n == gc_heap.rnamed_cap) {
    gc_heap.rnamed_cap = gc_heap.rnamed_cap ? gc_heap.rnamed_cap * 2 : 1024;
    gc_heap.rnamed = gc_xrealloc(gc_heap.rnamed, gc_heap.rnamed_cap * sizeof(void *));
  }
  gc_heap.rnamed[gc_heap.rnamed_n++] = start;
}

/* A remembered object's field, in the whole check: the young
 * collection traces it whether or not the roots reach its holder, so the
 * field rule and the lost-reference check are asked of it here too. */
static void rem_named_field(void *holder, void **slot) {
  void *st = v_object(*slot);
  verify_lost_found(*slot, st, "field of remembered", holder);
  verify_field_rule(*slot, st, slot, holder);
  rem_named_found(st);
}

/* The reached holders that are not young and name a young object in a
 * field, gathered by gc_verify_remembered's trace: the only holders its
 * missing-barrier check can report. */
static void **g_yholders;
static size_t g_yholders_n;
static size_t g_yholders_cap;

static void yholder_add(void *v) {
  if (g_yholders_n == g_yholders_cap) {
    g_yholders_cap = g_yholders_cap ? g_yholders_cap * 2 : 1024;
    g_yholders = gc_xrealloc(g_yholders, g_yholders_cap * sizeof(void *));
  }
  g_yholders[g_yholders_n++] = v;
}

/* Is H a carded object the young collection scans by its marked cards
 * (in the set as REMC, without CARD_ALL)? */
static int rem_by_cards(const AvantHeader *h) {
  return gc_carded(h) && (h->flags & AVANT_FLAG_REMC) && !(h->flags & AVANT_FLAG_CARD_ALL);
}

static void rem_root_slot(void **slot) {
  void *st = verify_trace_r(*slot);
  verify_lost_found(*slot, st, "root", (void *)slot);
  rem_named_found(st);
}

/* The check: a reached non-young holder that is not remembered must name
 * no young object. Two forms.
 *
 * The invariant itself, for a record: a
 * record that names a young object is remembered (REM), whatever names
 * the record. Generated code stores a reference into a record behind a
 * barrier or while the record is open (allocated, barriered or an
 * initialize's receiver since the last collecting call: young, or
 * remembered until the next collection, compiler/mir/fresh.av), and
 * runtime C barriers its stores into records, so at every young
 * collection the invariant holds of every record without the help of
 * R1'. A record R1' names this cycle (a root, a young
 * object's field or a remembered object's field names it) was passed
 * over once, because the trace scans it and so repairs the miss: a store
 * that lost its barrier (a planted defect: a fresh-store pass that
 * ignores collecting calls) was reported only once nothing named the
 * record any more, which no program of the suite reaches. It is reported
 * now at the first young collection after the store, with "not
 * remembered" in the line.
 *
 * An element buffer is asked the same: the fill of a fresh buffer
 * (an array literal, Array.new with a value or a block) stores each
 * element behind the buffer's barrier once the buffer may have been
 * promoted (compiler/mir/lower_arr.av, lower_block.av), and the runtime's
 * builders barrier theirs before the next collecting call. (A fill used
 * to store with no barrier and close with one, so a buffer a collection
 * promoted in the middle of its fill held young elements unremembered
 * until then, and a buffer that a root, a young object or a remembered
 * one named was passed over here.)
 *
 * A carded holder remembered by its cards (REMC without CARD_ALL) must
 * name young objects only from slots of its marked cards (the card
 * invariant): a young object named from a clear card is
 * reported as a missing barrier too, since the young collection would not
 * scan that slot. Only holders the verifier's own trace reaches are
 * asked: a dead object's fields are never read by the program or the
 * collector, and may name an address a new young object has taken since.
 * Returns the fields found; the first 32 are printed when PRINT. */
static uint64_t yholders_check(int print) {
  size_t i;
  uint64_t found = 0;
  for (i = 0; i < g_yholders_n; i++) {
    void *v = g_yholders[i];
    void *st;
    AvantHeader *h = avant_header(v);
    int by_cards;
    int named;
    if (verify_names_young(v, &st) || (h->flags & AVANT_FLAG_REM)) {
      continue;
    }
    named = vb_test(vb_named, v, AVANT_FLAG_MARKED);
    by_cards = (h->flags & AVANT_FLAG_REMC) != 0;
    if (by_cards && !rem_by_cards(h)) {
      continue;
    }
    EACH_REF_SLOT_WALK(v, slot, {
      void *y;
      if ((!by_cards || !gc_heap.cards[gc_card_index(slot)]) && verify_names_young(*slot, &y)) {
        found++;
        if (print && found <= 32) {
          Block *hb = block_of(h);
          fprintf(stderr,
                  "avant gc verify: missing barrier: holder %p field %ld names young %p "
                  "(holder flags=0x%x type=%u space=%d; young flags=0x%x)%s before coll=%llu\n",
                  v, (long)((uint8_t *)slot - (uint8_t *)v), y, h->flags, (unsigned)h->type_id,
                  hb ? (int)hb->space : -1, avant_header(y)->flags,
                  named ? ", not remembered (a root, a young object or a remembered one names the holder, so "
                          "this collection's trace still reaches the field)"
                        : "",
                  (unsigned long long)avant_g_stats.collections);
        }
      }
    });
  }
  return found;
}

static void verify_remembered_whole(void) {
  size_t i;
  uint64_t found;
  vb_ensure();
  /* Roots: reachability and R1'(a). */
  verify_each_root(rem_root_slot, 0);
  /* The trace from the roots; with the same lookup of each field, R1'(b)
   * (a young object's fields name what they reach) and the holders the
   * check below must look at (a non-young one naming a young object). */
  g_yholders_n = 0;
  while (gc_heap.work_n) {
    void *p = verify_pop();
    int py = (avant_header(p)->flags & AVANT_FLAG_YOUNG) != 0;
    int ny = 0;
    EACH_REF_SLOT_WALK(p, slot, {
      void *st = verify_trace_r(*slot);
      verify_lost_found(*slot, st, "field of", p);
      verify_field_rule(*slot, st, slot, p);
      if (st) {
        if (py) {
          rem_named_found(st);
        } else if (verify_young_at(st, NULL, NULL)) {
          ny = 1;
        }
      }
    });
    if (ny) {
      yholder_add(p);
    }
  }
  /* R1'(c): the fields of every remembered object; of a carded one
   * (REMC), the slots of its marked cards, which are all
   * the young collection scans of it, unless every card counts
   * (CARD_ALL). */
  {
    uint32_t ri;
    for (ri = 0; ri < gc_heap.rem_n; ri++) {
      void *obj = gc_heap.remset[ri];
      if (v_heap_payload(obj, NULL, NULL)) {
        if (rem_by_cards(avant_header(obj))) {
          EACH_CARD_SLOT(obj, slot, { rem_named_field(obj, slot); });
        } else {
          EACH_REF_SLOT_WALK(obj, slot, { rem_named_field(obj, slot); });
        }
      }
    }
  }
  found = yholders_check(1);
  if (found > 32) {
    fprintf(stderr, "avant gc verify: missing barrier: %llu fields in all before coll=%llu\n",
            (unsigned long long)found, (unsigned long long)avant_g_stats.collections);
  }
  gc_heap.missing_barriers += found;
  for (i = 0; i < gc_heap.rnamed_n; i++) {
    if (i + V_AHEAD < gc_heap.rnamed_n) {
      v_prefetch_bit(vb_named, gc_heap.rnamed[i + V_AHEAD]);
    }
    vb_clear(vb_named, gc_heap.rnamed[i], AVANT_FLAG_MARKED);
  }
  gc_heap.rnamed_n = 0;
  verify_clear_traced();
}

/* The stale-mark check: when a collection starts, no live object's
 * header carries MARKED, FORWARDED or VSEEN (no walk reaches a moved
 * object: their blocks are released, or keep only their survivors' start
 * bits). A young collection's marks end with it
 * (the noted list) and a full collection marks in the side bitmap, so a
 * header bit left over is a mark a later young collection would read as
 * "already scanned this cycle" and skip. Reports are counted in
 * gc_heap.stale_seen. */

static void verify_no_stale_one(AvantHeader *h, Block *b) {
  if (h->flags & (AVANT_FLAG_MARKED | AVANT_FLAG_FORWARDED | AVANT_FLAG_VSEEN | AVANT_FLAG_PROMOTED_NOW |
                  AVANT_FLAG_CARD_SCAN)) {
    if (gc_heap.stale_seen++ < 16) {
      fprintf(stderr,
              "avant gc verify: stale mark on %p flags=0x%x space=%d at the start of coll=%llu\n",
              payload_of(h), h->flags, b ? (int)b->space : -1,
              (unsigned long long)avant_g_stats.collections);
    }
  }
}

void gc_verify_no_stale_marks(void) {
  LargeIter it;
  AvantHeader *lh;
  EACH_MATURE_BLOCK(mb, { gc_foreach_block_object(mb, verify_no_stale_one); });
  gc_large_iter_init(&it);
  while ((lh = gc_large_next(&it))) {
    verify_no_stale_one(lh, NULL);
  }
}

/* The incremental verifier.
 * The kernel's soft-dirty bits (Documentation/admin-guide/mm/soft-dirty.rst)
 * say which pages of the process were written since they were last
 * cleared: writing "4" to /proc/self/clear_refs clears them all, and bit
 * 55 of a page's /proc/self/pagemap entry is set again by any write to
 * the page after that, by any thread, by the collector, by runtime C or
 * by the kernel on the program's behalf (a read(2) into a buffer). Only
 * the kernel's record decides what is skipped: never the collector's own
 * barriers, remembered set or cards, whose missing entry is what the
 * verifier exists to catch.
 *
 * What it makes incremental is the stale-mark check (gc_verify_no_stale_marks:
 * no live header carries MARKED, FORWARDED, VSEEN, PROMOTED_NOW or
 * CARD_SCAN when a collection starts), which walked every object of every
 * mature block at every collection: 97% of closures_churn's time under
 * AVANT_GC_VERIFY=1 AVANT_GC_STRESS=1. A stale mark is a header bit, and
 * a header bit changes only by a write to the header's page. So at a
 * young collection's start the check reads only the headers on pages
 * written since the last verification, which read every other header
 * (directly or, by the same argument, through an earlier one), right
 * before the bits were cleared (gc_verify_begin clears them as soon as
 * the check ends, before anything else of the collection writes). A
 * header on an untouched page holds what it held then. A block that was
 * not in the mature list at the last verification is read whole (the
 * stamp below), every large object's header is read, and a full
 * collection, the first verification and the program's exit read the
 * whole heap. The checks that depend on reachability (gc_verify_remembered,
 * gc_verify_sticky) are made incremental by the same bits and a record of
 * their own (below); gc_verify_lost (full collections)
 * stays whole.
 *
 * Where soft-dirty tracking is unavailable (a kernel without
 * CONFIG_MEM_SOFT_DIRTY, an unreadable pagemap, a refused clear) the probe
 * (once, at the SD_WARM-th verification; a shorter program is whole) says so, sd_mode stays 0 and every verification is whole, as
 * before; a later refusal of either file turns it off for the rest of the
 * run, as does a forked child (sd_pid). The statistics line says which
 * mode ran (verify=). */
#define SD_BIT (1ULL << 55)

static int sd_pagemap = -1;
static int sd_clear = -1;
/* The process the two files were opened by: /proc/self is resolved at
 * open, so a forked child (no exec) would read and clear its parent's
 * bits, which would make the parent's next skip unsound. A child runs the
 * whole verifier. */
static pid_t sd_pid;
/* The bits were cleared at an earlier verification and every
 * verification since read the pages they report (incremental may follow;
 * the bits are kept across verifications, see gc_verify_begin). */
static int sd_based;
/* The pages the last incremental read reported written, and the
 * verifications since the last clear. */
static size_t sd_dirty;
static uint32_t sd_since_clear;
static uint64_t *sd_map;
static size_t sd_map_cap;
/* One bit per block of the committed heap: in the mature list at the last
 * verification. */
static uint64_t *sd_seen;
static size_t sd_seen_words;

static int sd_clear_all(void) {
  return pwrite(sd_clear, "4", 1, 0) == 1;
}

/* The pagemap entries of N pages from ADDR into OUT; 1 when all read. */
static int sd_read(const void *addr, size_t n, uint64_t *out) {
  size_t want = n * sizeof(uint64_t);
  off_t at = (off_t)((uintptr_t)addr / PAGE_SIZE * sizeof(uint64_t));
  size_t got = 0;
  while (got < want) {
    ssize_t k = pread(sd_pagemap, (uint8_t *)out + got, want - got, at + (off_t)got);
    if (k <= 0) {
      return 0;
    }
    got += (size_t)k;
  }
  return 1;
}

/* The written pages by the pagemap file's PAGEMAP_SCAN ioctl (newer
 * kernels), the same record the file's entries hold: a read of the file
 * gives every page an 8-byte entry the kernel builds from the page (its
 * frame, its kind, whether it is mapped once: a lookup of the page for
 * each present one, most of the kernel's time in a verification), the
 * ioctl only the ranges of pages whose soft-dirty bit is set, from the
 * page table's bit and the mapping's as the file's entry reads them. Used
 * only when the probe found both answering alike (sd_scan_probe); a failed
 * call reads the file instead, then and for the rest of the run. */
#if defined(__linux__) && defined(_IOWR)
/* The ioctl's argument and result, as <linux/fs.h> declares them (that
 * header is not included: its BLOCK_SIZE would replace the collector's). */
struct sd_page_region {
  uint64_t start;
  uint64_t end;
  uint64_t categories;
};
struct sd_scan_arg {
  uint64_t size;
  uint64_t flags;
  uint64_t start;
  uint64_t end;
  uint64_t walk_end;
  uint64_t vec;
  uint64_t vec_len;
  uint64_t max_pages;
  uint64_t category_inverted;
  uint64_t category_mask;
  uint64_t category_anyof_mask;
  uint64_t return_mask;
};
#define SD_PAGEMAP_SCAN _IOWR('f', 16, struct sd_scan_arg)
#define SD_PAGE_IS_SOFT_DIRTY (1ULL << 7)
static int sd_scan;
static struct sd_page_region sd_vec[512];

static int sd_scan_dirty(const void *addr, size_t n, uint64_t *out) {
  uint64_t lo = (uint64_t)(uintptr_t)addr;
  uint64_t end = lo + (uint64_t)n * PAGE_SIZE;
  uint64_t at = lo;
  memset(out, 0, n * sizeof(uint64_t));
  while (at < end) {
    struct sd_scan_arg a;
    long k;
    long j;
    memset(&a, 0, sizeof a);
    a.size = sizeof a;
    a.start = at;
    a.end = end;
    a.vec = (uint64_t)(uintptr_t)sd_vec;
    a.vec_len = sizeof sd_vec / sizeof sd_vec[0];
    a.category_mask = SD_PAGE_IS_SOFT_DIRTY;
    a.return_mask = SD_PAGE_IS_SOFT_DIRTY;
    k = ioctl(sd_pagemap, SD_PAGEMAP_SCAN, &a);
    if (k < 0) {
      return 0;
    }
    for (j = 0; j < k; j++) {
      uint64_t p;
      if (sd_vec[j].start < at || sd_vec[j].end > end || sd_vec[j].start > sd_vec[j].end) {
        return 0;
      }
      for (p = (sd_vec[j].start - lo) / PAGE_SIZE; p < (sd_vec[j].end - lo) / PAGE_SIZE; p++) {
        out[p] = SD_BIT;
      }
    }
    if (a.walk_end >= end) {
      break;
    }
    if (a.walk_end <= at) {
      return 0;
    }
    at = a.walk_end;
  }
  return 1;
}

/* Do the file and the ioctl say the same of pages written before and after
 * a clear, and of a mapping made after it and never written (the kernel
 * counts every page of a new mapping written, and of a mapping a new one
 * was merged into: so the written pattern is asked before the new one is
 * made, and agreement after)? */
static int sd_scan_agree(const volatile uint8_t *a, size_t n, uint64_t *f, uint64_t *s) {
  size_t i;
  if (!sd_read((const void *)a, n, f) || !sd_scan_dirty((const void *)a, n, s)) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    if ((f[i] & SD_BIT) != s[i]) {
      return 0;
    }
  }
  return 1;
}

static int sd_scan_probe(void) {
  uint64_t f[4];
  uint64_t s[4];
  int ok = 0;
  int i;
  volatile uint8_t *pg = mmap(NULL, 4 * PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  volatile uint8_t *fresh;
  if (pg == MAP_FAILED) {
    return 0;
  }
  for (i = 0; i < 4; i++) {
    pg[(size_t)i * PAGE_SIZE] = 1;
  }
  if (sd_clear_all()) {
    pg[PAGE_SIZE] = 2;
    pg[3 * PAGE_SIZE] = 2;
    ok = sd_scan_agree(pg, 4, f, s) && !s[0] && s[1] && !s[2] && s[3];
    fresh = ok ? mmap(NULL, PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) : MAP_FAILED;
    if (fresh != MAP_FAILED) {
      ok = sd_scan_agree(fresh, 1, f, s) && sd_scan_agree(pg, 4, f, s);
      munmap((void *)fresh, PAGE_SIZE);
    } else {
      ok = 0;
    }
  }
  munmap((void *)pg, 4 * PAGE_SIZE);
  return ok;
}
#endif

/* The soft-dirty bits of N pages from ADDR into OUT (SD_BIT where set;
 * the other bits of a pagemap entry may be set too); 1 when all read. */
static int sd_read_dirty(const void *addr, size_t n, uint64_t *out) {
#ifdef SD_PAGEMAP_SCAN
  if (sd_scan) {
    if (sd_scan_dirty(addr, n, out)) {
      return 1;
    }
    sd_scan = 0;
  }
#endif
  return sd_read(addr, n, out);
}

static void sd_off(void) {
  gc_heap.sd_mode = 0;
  sd_based = 0;
}

/* The probe: a fresh page is written, the bits are cleared, the page must
 * read clean, it is written again, and it must read dirty. */
static int sd_probe(void) {
  volatile uint8_t *pg;
  uint64_t e = 0;
  int ok = 0;
  sd_pid = getpid();
  sd_pagemap = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
  sd_clear = open("/proc/self/clear_refs", O_WRONLY | O_CLOEXEC);
  if (sd_pagemap < 0 || sd_clear < 0) {
    return 0;
  }
  pg = mmap(NULL, PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (pg == MAP_FAILED) {
    return 0;
  }
  pg[0] = 1;
  if (sd_clear_all() && sd_read((const void *)pg, 1, &e) && !(e & SD_BIT)) {
    pg[0] = 2;
    ok = sd_read((const void *)pg, 1, &e) && (e & SD_BIT);
  }
  munmap((void *)pg, PAGE_SIZE);
#ifdef SD_PAGEMAP_SCAN
  sd_scan = ok && sd_scan_probe();
#endif
  return ok;
}

static void gc_verify_held_check(void);

static void verify_at_exit_check(void) {
  gc_verify_held_check();
  gc_verify_begin(1);
  gc_verify_remembered();
  /* The proof's oracle once more: the log, every old object that
   * is not logged, and the conclusion when the proof holds here. */
  gc_verify_proof(1, gc_proof_check() != PROOF_INTACT ? 0 : gc_heap.proof.grown == PROOF_INTACT ? 1 : 2);
}

static void verify_at_exit(void) {
  gc_verify_exit_run(verify_at_exit_check);
}

/* The probe runs once, at the SD_WARM-th verification (below): a short
 * program never opens the two files (the gate's VERIFY pass runs
 * thousands of them). */
static int sd_probed;

static void sd_probe_once(void) {
  sd_probed = 1;
  gc_heap.sd_mode = sd_probe();
  if (!gc_heap.sd_mode) {
    if (sd_pagemap >= 0) {
      close(sd_pagemap);
    }
    if (sd_clear >= 0) {
      close(sd_clear);
    }
    sd_pagemap = sd_clear = -1;
  }
}

void gc_verify_init(void) {
  atexit(verify_at_exit);
}

static void sd_walk_page(Block *b, int page) {
  int w;
  for (w = page * (PAGE_SIZE / 512); w < (page + 1) * (int)(PAGE_SIZE / 512); w++) {
    uint64_t bits = b->start[w];
    while (bits) {
      int bit = __builtin_ctzll(bits);
      verify_no_stale_one((AvantHeader *)(b->base + ((size_t)w * 64 + (size_t)bit) * 8), b);
      bits &= bits - 1;
    }
  }
}

/* The stale-mark check over the pages written since the last verification;
 * 0 when the pagemap could not be read (the caller then walks the whole heap). */
static int verify_no_stale_marks_incr(void) {
  size_t pages = gc_heap.committed / PAGE_SIZE;
  size_t blocks = gc_heap.committed >> BLOCK_SHIFT;
  LargeIter it;
  AvantHeader *lh;
  if (pages > sd_map_cap) {
    sd_map_cap = pages;
    sd_map = gc_xrealloc(sd_map, sd_map_cap * sizeof(uint64_t));
  }
  if (!sd_read_dirty(gc_heap.base, pages, sd_map)) {
    return 0;
  }
  {
    size_t i;
    sd_dirty = 0;
    for (i = 0; i < pages; i++) {
      sd_dirty += (size_t)((sd_map[i] >> 55) & 1ULL);
    }
  }
  EACH_MATURE_BLOCK(b, {
    size_t bi = (size_t)(b->base - gc_heap.base) >> BLOCK_SHIFT;
    size_t p0 = (size_t)(b->base - gc_heap.base) / PAGE_SIZE;
    int p;
    if (bi >= blocks || bi / 64 >= sd_seen_words || !((sd_seen[bi / 64] >> (bi % 64)) & 1)) {
      gc_foreach_block_object(b, verify_no_stale_one);
      gc_heap.v_pages_checked += BLOCK_SIZE / PAGE_SIZE;
    } else {
      for (p = 0; p < (int)(BLOCK_SIZE / PAGE_SIZE); p++) {
        if (sd_map[p0 + (size_t)p] & SD_BIT) {
          sd_walk_page(b, p);
          gc_heap.v_pages_checked++;
        } else {
          gc_heap.v_pages_skipped++;
        }
      }
    }
  });
  gc_large_iter_init(&it);
  while ((lh = gc_large_next(&it))) {
    verify_no_stale_one(lh, NULL);
  }
  return 1;
}

/* The mature list as of this verification (the stamp the next one reads). */
static void sd_stamp(void) {
  size_t blocks = gc_heap.committed >> BLOCK_SHIFT;
  size_t words = (blocks + 63) / 64;
  if (words > sd_seen_words) {
    sd_seen = gc_xrealloc(sd_seen, words * sizeof(uint64_t));
    sd_seen_words = words;
  }
  memset(sd_seen, 0, sd_seen_words * sizeof(uint64_t));
  EACH_MATURE_BLOCK(b, {
    size_t bi = (size_t)(b->base - gc_heap.base) >> BLOCK_SHIFT;
    sd_seen[bi / 64] |= 1ULL << (bi % 64);
  });
}

/* The choice between the two forms. The first SD_WARM verifications are
 * whole (a short
 * program never write-protects its pages); from then on, where soft-dirty
 * tracking works, every young collection's verification is incremental
 * for the rest of the run, unless a check reports (then every check is
 * whole, so the reports are the whole verifier's) or soft-dirty stops
 * (a fork, a refused read: sd_off). Full collections stay whole.
 *
 * An earlier form priced the two as the program ran and took the cheaper one,
 * trying the other every 64 verifications. Each switch restarts the
 * record and the soft-dirty bits, so the first incremental checks after
 * one rebase and fall back to the whole check: the cheaper form per
 * measurement was the dearer one over a run (the gate's
 * verified compiler dump 52-104 s priced, 36.65 s and 0 fallbacks
 * incremental throughout). Measured on four VERIFY +
 * STRESS rows, the incremental form throughout was not slower than the
 * whole form nor than the priced choice on any of them except
 * inc_by_slice_mature, where it is within a few percent of both.
 * Both forms check the same, so
 * the choice changes the time only, never the reports.
 *
 * Which pages are skipped is still decided by the kernel's record alone. */
#ifndef SD_WARM
#define SD_WARM 256u
#endif
/* The bits are cleared again when the last read found more than a
 * SD_CLEAR_FRAC-th of the heap's pages written, or after SD_CLEAR_MAX
 * verifications: a clear write-protects every page of the
 * process, so each page's first write after it faults in the kernel (under
 * AVANT_GC_STRESS about 0.14 ms per collection on an 8 MB heap, the clear
 * alone 45 us); between clears the reads report every page written since
 * the last clear, a superset of those written since the last verification,
 * which is all an incremental check needs. */
#ifndef SD_CLEAR_FRAC
#define SD_CLEAR_FRAC 4u
#endif
#ifndef SD_CLEAR_MAX
#define SD_CLEAR_MAX 64u
#endif

/* The incremental reachability checks. The checks that depend on reachability,
 * gc_verify_remembered
 * before a young collection (M: lost references, missing barriers) and
 * gc_verify_sticky after its trace and copy (T: references to a moved
 * object's old copy, young objects not promoted, lines of reached objects
 * about to be freed), traced the whole live heap at every collection. A
 * young collection moves and frees only objects that were young when it
 * began, so a slot that names a mature object keeps naming that live,
 * unmoved object as long as the slot is not written, no full collection
 * runs and nothing frees a mature object outside a collection. The
 * record (pg_rec) is the verifier's own: the heap pages where its last
 * examination found a slot naming a young object, a moved object's old
 * copy or heap memory where no object lives (a volatile slot), plus the
 * pages of the young blocks and of the young large objects. An
 * incremental check examines the pages the kernel reports written since
 * the last verification (soft-dirty, sd_map) and the pages of the record
 * (together pg_hot), and every young object it reaches; every other slot
 * is one the last examination found naming a mature object, unwritten
 * since, so it gives no report now. Nothing is decided by the
 * collector's barriers, remembered set or cards.
 *
 * Which objects are reached is not known without the whole trace, so an
 * incremental check proves only that the whole one would be silent: it
 * traces from the roots (and, for T, the remembered set) into every
 * object that is young or has a slot on a hot page, then treats every
 * object with a slot on a hot page as reached too (pg_hot's "sources",
 * whose slots there it examines), and applies every check as the whole
 * check would, counting candidates instead of printing. Its reached set
 * contains every reached object that has a slot on a hot page or is
 * young; R1' names only what the roots, the remembered objects and the
 * young objects reached from the roots name (so it names no more than the
 * whole check does). So every report of the whole check is a candidate.
 * With no candidate the whole check would have been silent; with any,
 * the whole check runs at once and prints the reports (a fallback), and
 * from the first report on every check is whole (v_reported). The
 * reports are therefore the whole verifier's, always.
 *
 * The record starts empty-and-unknown (v_rec_all: every page is hot)
 * after every whole verification, every full collection (it moves and
 * frees mature objects after its own verification), every free of a
 * mature object outside a collection (gc_verify_rebase: a growth's freed
 * buffer, a trim), and a fallback; such a "rebasing" pass examines every
 * object, so objects the last whole trace did not reach are recorded too.
 * Full collections, the first SD_WARM verifications and the program's
 * exit stay whole; the stale-mark check (gc_verify_begin) takes the same
 * form. */

/* VI_FORCE, settable at build time for a proof (a side-by-side run):
 * 1 makes every M and T whole, 2 makes every verification after the first
 * incremental (no warm-up when SD_WARM is set to 1 too; the
 * normal build is incremental after the warm-up anyway). */
#ifndef VI_FORCE
#define VI_FORCE 0
#endif
/* This collection's M and T are incremental. */
static int v_incr_now;
/* A check has reported: every later one is whole. */
static int v_reported;
/* The record holds nothing yet: every page is hot. */
static int v_rec_all = 1;
/* The reports of gc_verify_defrag (no counter of its own before). */
static uint64_t v_defrag_reports;
/* Set by a free of a mature object outside a collection (avant_gc_los.c). */
int gc_verify_rebase;

static uint64_t v_report_count(void) {
  return gc_heap.verify_untraced + gc_heap.missing_barriers + gc_heap.stale_seen + gc_heap.verify_lost +
         v_defrag_reports;
}

/* A collection's first verification step (gc_collect, under
 * AVANT_GC_VERIFY, after the quarantine's release): the stale-mark check,
 * whole at a full collection (FULL), during the warm-up and without soft-dirty
 * tracking; else over the written pages. It also chooses the form of
 * this collection's M and T: incremental exactly when the stale-mark check is
 * (sd_map then holds the pages written since the last verification) and
 * no check has reported. After the warm-up the bits are kept cleared for
 * the next verification, so every later write, the collection's own
 * included, is seen by it. */
/* gc_verify_marks_old's incremental form (its comment): sd_map holds,
 * at this verification, the pages written since the last one (the
 * stale-mark check read it, incremental); and the last verification ran
 * the side-mark check whole or incrementally and found nothing, with no
 * full collection since (only a full collection sets side marks). */
static int vmo_sd_fresh;
static int vmo_valid;
/* The marks whose headers it did not read (the statistics line's
 * verify_marks_clean). */
static uint64_t vmo_clean;

uint64_t gc_verify_marks_clean(void) {
  return vmo_clean;
}

void gc_verify_begin(int full) {
  int incr = 0;
  if (!sd_probed && gc_heap.v_whole + gc_heap.v_incr + 1 >= SD_WARM) {
    sd_probe_once();
  }
  if (gc_heap.sd_mode && getpid() != sd_pid) {
    sd_off();
  }
  if (v_report_count()) {
    v_reported = 1;
  }
  vmo_sd_fresh = 0;
  if (full) {
    vmo_valid = 0;
  }
  if (gc_heap.sd_mode && !full && sd_based && verify_no_stale_marks_incr()) {
    gc_heap.v_incr++;
    incr = 1;
    vmo_sd_fresh = 1;
  } else {
    gc_verify_no_stale_marks();
    gc_heap.v_whole++;
  }
  if (gc_verify_rebase) {
    gc_verify_rebase = 0;
    v_rec_all = 1;
  }
  v_incr_now = incr && !v_reported && VI_FORCE != 1;
  if (full) {
    v_rec_all = 1;
    vr_valid = 0;
  } else if (!v_incr_now) {
    v_rec_all = 1;
  }
  if (!gc_heap.sd_mode) {
    return;
  }
  /* A short program (the suite's thousands of small ones) never asks the
   * kernel: its first SD_WARM verifications are whole, so it pays neither
   * the probe, the clear nor the write faults after it (with SD_WARM at
   * 16 the gate's VERIFY pass spent about 4 s more system time). */
  if (gc_heap.v_whole + gc_heap.v_incr < SD_WARM && VI_FORCE != 2) {
    sd_based = 0;
    return;
  }
  /* The bits stay while this verification read them (incremental), few
   * pages were written and the last clear is recent. */
  if (sd_based && incr && sd_dirty <= (size_t)(gc_heap.committed / PAGE_SIZE) / SD_CLEAR_FRAC &&
      ++sd_since_clear < SD_CLEAR_MAX) {
    return;
  }
  sd_stamp();
  sd_since_clear = 0;
  vb_side = 1;
  if (!sd_clear_all()) {
    sd_off();
    return;
  }
  sd_based = 1;
}

/* One bit per heap page: the record (pg_rec, from the last T), the record
 * M builds for T (pg_recm), the one being built (pg_out) and the pages
 * the running check examines (pg_hot). */
static uint64_t *pg_rec;
static uint64_t *pg_recm;
static uint64_t *pg_out;
static uint64_t *pg_hot;
static size_t pg_words;
static uint64_t vi_cand;
/* M's trace from the roots (its young objects name for R1'), not from
 * the sources. */
static int vi_from_roots;

static uint64_t *pg_grow(uint64_t *m, size_t words) {
  m = gc_xrealloc(m, words * sizeof(uint64_t));
  memset(m + pg_words, 0, (words - pg_words) * sizeof(uint64_t));
  return m;
}

static size_t pg_ensure(void) {
  size_t pages = (size_t)(gc_heap.committed / PAGE_SIZE);
  size_t words = (pages + 63) / 64;
  if (words > pg_words) {
    pg_rec = pg_grow(pg_rec, words);
    pg_recm = pg_grow(pg_recm, words);
    pg_out = pg_grow(pg_out, words);
    pg_hot = pg_grow(pg_hot, words);
    pg_words = words;
  }
  return pages;
}

static inline void pg_set(uint64_t *m, size_t pi) {
  m[pi >> 6] |= 1ULL << (pi & 63);
}

/* pg_hot: the pages of REC and the pages sd_map reports written (PAGES of
 * them), or every page while the record is unknown; pg_out is cleared. */
static void pg_build_hot(const uint64_t *rec, size_t pages) {
  size_t words = (pages + 63) / 64;
  size_t w;
  memset(pg_out, 0, pg_words * sizeof(uint64_t));
  if (v_rec_all) {
    memset(pg_hot, 0xff, words * sizeof(uint64_t));
    return;
  }
  for (w = 0; w < words; w++) {
    uint64_t bits = rec[w];
    size_t i;
    for (i = 0; i < 64 && w * 64 + i < pages; i++) {
      bits |= ((sd_map[w * 64 + i] >> 55) & 1ULL) << i;
    }
    pg_hot[w] = bits;
  }
}

/* Is the slot or byte at A on a hot page (outside the heap: always)? */
static inline int vi_hot(const void *a) {
  uintptr_t off;
  size_t pi;
  if (!heap_offset(a, &off)) {
    return 1;
  }
  pi = (size_t)(off / PAGE_SIZE);
  return (int)((pg_hot[pi >> 6] >> (pi & 63)) & 1ULL);
}

static inline int vi_has_refs(const AvantHeader *h) {
  uint32_t id = h->type_id;
  return id == AVANT_TYPE_PTRS || (id != AVANT_TYPE_BYTES && id < MAX_TYPES && gc_heap.type_set[id]);
}

/* Does the trace go into START: a young object, one outside the heap, or
 * one with a slot on a hot page? */
static inline int vi_wants(void *start) {
  AvantHeader *h = avant_header(start);
  uintptr_t off;
  size_t p0;
  size_t p1;
  if (h->flags & AVANT_FLAG_YOUNG) {
    return 1;
  }
  if (!heap_offset(start, &off)) {
    return 1;
  }
  if (!vi_has_refs(h) || !h->size) {
    return 0;
  }
  p0 = (size_t)(off / PAGE_SIZE);
  p1 = (size_t)((off + h->size - 1) / PAGE_SIZE);
  while (p0 <= p1) {
    uint64_t w = pg_hot[p0 >> 6] >> (p0 & 63);
    if (w) {
      return p0 + (size_t)__builtin_ctzll(w) <= p1;
    }
    p0 = (p0 | 63) + 1;
  }
  return 0;
}

/* verify_trace_r for an incremental check: the object P names (its start
 * before a forward), traced when vi_wants it. */
static inline __attribute__((always_inline)) void *vi_trace(void *p) {
  void *found = v_object(p);
  void *start = found;
  if (!start) {
    return NULL;
  }
  if (avant_header(start)->flags & AVANT_FLAG_FORWARDED) {
    start = gc_forward_of(avant_header(start));
  }
  if (vi_wants(start)) {
    verify_visit(start);
  }
  return found;
}

/* A slot the check examined: its page joins pg_out when the slot is
 * volatile (names a young object, a moved one's old copy, or heap memory
 * with no object). FOUND is what vi_trace returned. */
static inline void vi_note(void **slot, void *found) {
  uintptr_t off;
  uintptr_t o2;
  if (!heap_offset(slot, &off)) {
    return;
  }
  if (found ? (avant_header(found)->flags & (AVANT_FLAG_YOUNG | AVANT_FLAG_FORWARDED)) != 0
            : heap_offset(*slot, &o2)) {
    pg_set(pg_out, (size_t)(off / PAGE_SIZE));
  }
}

static inline int vi_lost(void *p, void *found) {
  uintptr_t off;
  return p && !found && heap_offset(p, &off);
}

/* The slots of P the check examines: every slot of a young object or one
 * outside the heap (ALL), else the slots on hot pages (a pointer array
 * page by page). */
#define VI_EACH_SLOT(P, ALL, SLOT, CALL)                                                  \
  do {                                                                                  \
    void **vis_p_ = (void **)(P);                                                       \
    const AvantHeader *vis_h_ = avant_header(vis_p_);                                   \
    if (!(ALL) && vis_h_->type_id == AVANT_TYPE_PTRS) {                                 \
      void **vis_s_ = vis_p_;                                                           \
      void **vis_e_ = vis_p_ + vis_h_->size / sizeof(void *);                           \
      while (vis_s_ < vis_e_) {                                                         \
        void **vis_n_ = (void **)(((uintptr_t)vis_s_ & ~(uintptr_t)(PAGE_SIZE - 1)) + PAGE_SIZE); \
        if (vis_n_ > vis_e_) {                                                          \
          vis_n_ = vis_e_;                                                              \
        }                                                                               \
        if (vi_hot(vis_s_)) {                                                           \
          void **SLOT;                                                                  \
          for (SLOT = vis_s_; SLOT < vis_n_; SLOT++) {                                  \
            CALL;                                                                       \
          }                                                                             \
        }                                                                               \
        vis_s_ = vis_n_;                                                                \
      }                                                                                 \
    } else {                                                                            \
      EACH_REF_SLOT_WALK(vis_p_, SLOT, {                                                     \
        if ((ALL) || vi_hot(SLOT)) {                                                    \
          CALL;                                                                         \
        }                                                                               \
      });                                                                               \
    }                                                                                   \
  } while (0)

static inline int vi_all(void *p) {
  uintptr_t off;
  return (avant_header(p)->flags & AVANT_FLAG_YOUNG) || !heap_offset(p, &off);
}

/* yholders_check in an incremental check: the same question of the same
 * holders, asked of the slots
 * VI_EACH_SLOT examines (every slot of a young holder, the slots on hot
 * pages of the others) instead of every slot. A slot on a page not
 * written since the last verification held, then, a reference that the
 * collection after it left naming a mature object or nothing (a young
 * collection promotes or frees every young object and fixes up every
 * slot naming a moved one, which writes its page), and it still holds
 * it: it cannot name a young object now, as vi_m_slot's skip of the same
 * slots says (M's incremental form). Once every slot of every
 * holder was walked and looked up at every incremental check: a buffer
 * of N references that names one young object costs N lookups a
 * collection, n^2/2 over a stress run that fills it (late_starts.av).
 * A candidate sends the check to the whole form, which walks
 * every slot and prints, as before. */
static uint64_t yholders_check_hot(void) {
  size_t i;
  uint64_t found = 0;
  for (i = 0; i < g_yholders_n; i++) {
    void *v = g_yholders[i];
    void *st;
    AvantHeader *h = avant_header(v);
    int by_cards;
    if (verify_names_young(v, &st) || (h->flags & AVANT_FLAG_REM)) {
      continue;
    }
    by_cards = (h->flags & AVANT_FLAG_REMC) != 0;
    if (by_cards && !rem_by_cards(h)) {
      continue;
    }
    VI_EACH_SLOT(v, vi_all(v), slot, {
      void *y;
      if ((!by_cards || !gc_heap.cards[gc_card_index(slot)]) && verify_names_young(*slot, &y)) {
        found++;
      }
    });
  }
  return found;
}

/* Was START, an object that is not young, unreached by the last whole T
 * (and not visited since)? The last whole trace proved it unreached;
 * nothing has named it since, or M would have found the slot or root
 * that does (vi_m_slot: a first such name is a slot written since, or a
 * root, and both are examined). So an incremental check passes over it
 * as a source and in the young blocks' line check: an object that is
 * unreached gives no report in the whole check either. A large object's
 * run may be reused for a new object, which the last trace cannot know:
 * every large object born since it is marked reached at its birth
 * (gc_verify_large_born), so a large object is unreached only when it
 * was there, dead, at the last whole trace. Large objects were once never
 * passed over: then a dead pointer buffer on a hot page (every page is
 * hot after a fallback) named objects the trace had proved unreached,
 * every check fell back to the whole one again, and the compiler's dump
 * under a 1 MiB young generation made a third of its checks whole until
 * a full collection freed the buffer. */
static inline int vr_unreached(void *start) {
  AvantHeader *h = avant_header(start);
  uintptr_t off;
  uint64_t g;
  uint8_t kind;
  if (!vr_valid || (h->flags & (AVANT_FLAG_YOUNG | AVANT_FLAG_PROMOTED_NOW)) || !heap_offset(h, &off)) {
    return 0;
  }
  kind = gc_heap.chunks[off >> CHUNK_SHIFT].kind;
  if (kind != CHUNK_SMALL && kind != CHUNK_LARGE && kind != CHUNK_HUGE) {
    return 0;
  }
  g = (uint64_t)off >> 3;
  return !((vb_reach[g >> 6] >> (g & 63)) & 1ULL);
}

/* A large object is born (gc_los_alloc): it counts as reached by the last
 * whole T (vr_unreached), since that trace cannot have seen it. */
void gc_verify_large_born(AvantHeader *h) {
  uintptr_t off;
  uint64_t g;
  if (!vr_valid || !vb_side || !heap_offset(h, &off)) {
    return;
  }
  vb_ensure();
  g = (uint64_t)off >> 3;
  vb_reach[g >> 6] |= 1ULL << (g & 63);
}

/* An object of a hot page that is not young becomes a source. */
static void vi_source(void *start) {
  AvantHeader *h = avant_header(start);
  if ((h->flags & (AVANT_FLAG_YOUNG | AVANT_FLAG_FORWARDED)) || !vi_has_refs(h) || vr_unreached(start)) {
    return;
  }
  verify_visit(start);
}

static void vi_source_page(size_t pi) {
  uintptr_t off = (uintptr_t)pi * PAGE_SIZE;
  uint8_t *a = gc_heap.base + off;
  uint8_t kind = gc_heap.chunks[off >> CHUNK_SHIFT].kind;
  void *c;
  if (kind == CHUNK_SMALL) {
    size_t wd;
    size_t w0 = (size_t)(off >> 3) / 64;
    if (!gc_heap.blocks[off >> BLOCK_SHIFT].in_use) {
      return;
    }
    /* The object that began before the page and covers its first byte,
     * then every object that begins on it. */
    c = gc_object_payload(a, NULL, NULL);
    if (c) {
      vi_source(c);
    }
    for (wd = w0; wd < w0 + PAGE_SIZE / 512; wd++) {
      uint64_t sb = gc_heap.starts[wd];
      while (sb) {
        size_t g = wd * 64 + (size_t)__builtin_ctzll(sb);
        sb &= sb - 1;
        vi_source(gc_heap.base + g * 8 + sizeof(AvantHeader));
      }
    }
  } else if (kind == CHUNK_LARGE || kind == CHUNK_HUGE || kind == CHUNK_HUGE_CONT) {
    c = gc_object_payload(a, NULL, NULL);
    if (!c) {
      c = gc_object_payload(a + sizeof(AvantHeader), NULL, NULL);
    }
    if (c) {
      vi_source(c);
    }
  }
}

/* Every source of the hot pages, each traced to the end by EXAMINE. */
static void vi_sources(size_t pages, void (*examine)(void *)) {
  size_t w;
  for (w = 0; w * 64 < pages; w++) {
    uint64_t bits = pg_hot[w];
    while (bits) {
      size_t pi = w * 64 + (size_t)__builtin_ctzll(bits);
      bits &= bits - 1;
      if (pi >= pages) {
        break;
      }
      vi_source_page(pi);
      while (gc_heap.work_n) {
        examine(verify_pop());
      }
    }
  }
}

/* M's examination of one slot of P (PY: P is young). */
/* The word's examination reads the slot and the object's flags once:
 * nothing the examination writes (the verifier's own lists and bits, and
 * outside the heap's side bits the header's VSEEN) is a slot or one of the
 * flags it tests. */
static inline __attribute__((always_inline)) void vi_m_slot(void **slot, int py, int *ny) {
  void *w = *slot;
  void *st = vi_trace(w);
  uint16_t fl;
  if (!st) {
    /* vi_lost, then vi_note with nothing found. */
    if (vi_lost(w, st)) {
      vi_cand++;
      vi_note(slot, st);
    }
    return;
  }
  fl = avant_header(st)->flags;
  /* The field rule (verify_field_rule: the whole check reports it), and
   * an object the last whole T proved unreached named again. */
  vi_cand += (uint64_t)field_rule_broken(w, st) + (uint64_t)vr_unreached(st);
  if (fl & (AVANT_FLAG_YOUNG | AVANT_FLAG_FORWARDED)) {
    vi_note(slot, st);
  }
  if (py) {
    if (vi_from_roots) {
      rem_named_found(st);
    }
  } else if (fl & AVANT_FLAG_YOUNG) {
    *ny = 1;
  }
}

/* rem_named_field in an incremental check: a broken or lost field is a
 * candidate. */
static void vi_rem_named_field(void **slot) {
  void *st = v_object(*slot);
  vi_cand += (uint64_t)vi_lost(*slot, st);
  vi_cand += (uint64_t)field_rule_broken(*slot, st);
  rem_named_found(st);
}

static void vi_m_object(void *p) {
  int py = (avant_header(p)->flags & AVANT_FLAG_YOUNG) != 0;
  int ny = 0;
  VI_EACH_SLOT(p, vi_all(p), slot, vi_m_slot(slot, py, &ny));
  if (ny) {
    yholder_add(p);
  }
}

static void vi_m_root(void **slot) {
  void *st = vi_trace(*slot);
  vi_cand += (uint64_t)vi_lost(*slot, st);
  vi_cand += (uint64_t)(st && vr_unreached(st));
  rem_named_found(st);
}

static void vi_m_end(void) {
  size_t i;
  for (i = 0; i < gc_heap.rnamed_n; i++) {
    if (i + V_AHEAD < gc_heap.rnamed_n) {
      v_prefetch_bit(vb_named, gc_heap.rnamed[i + V_AHEAD]);
    }
    vb_clear(vb_named, gc_heap.rnamed[i], AVANT_FLAG_MARKED);
  }
  gc_heap.rnamed_n = 0;
  verify_clear_traced();
}

/* M, incremental: 1 when it proved the whole check silent (pg_recm then
 * holds its record), 0 when it found a candidate (nothing is left set). */
static int vi_remembered(void) {
  size_t pages;
  vb_ensure();
  pages = pg_ensure();
  pg_build_hot(pg_rec, pages);
  vi_cand = 0;
  g_yholders_n = 0;
  vi_from_roots = 1;
  verify_each_root(vi_m_root, 0);
  while (gc_heap.work_n) {
    vi_m_object(verify_pop());
  }
  vi_from_roots = 0;
  vi_sources(pages, vi_m_object);
  /* R1'(c) from the remembered objects' slots on hot pages: a slot
   * elsewhere names a mature object, which may go unnamed here (R1' then
   * names less than the whole check's, never more). */
  {
    uint32_t ri;
    for (ri = 0; ri < gc_heap.rem_n; ri++) {
      void *obj = gc_heap.remset[ri];
      if (v_heap_payload(obj, NULL, NULL)) {
        if (rem_by_cards(avant_header(obj))) {
          EACH_CARD_SLOT(obj, slot, {
            if (vi_hot(slot)) {
              vi_rem_named_field(slot);
            }
          });
        } else {
          VI_EACH_SLOT(obj, vi_all(obj), slot, vi_rem_named_field(slot));
        }
      }
    }
  }
  vi_cand += yholders_check_hot();
  vi_m_end();
  if (vi_cand) {
    return 0;
  }
  {
    uint64_t *x = pg_recm;
    pg_recm = pg_out;
    pg_out = x;
  }
  /* pg_recm is complete: T reads it, not every page. */
  v_rec_all = 0;
  return 1;
}

/* T's examination of one slot, and of one object. */
static inline __attribute__((always_inline)) void vi_t_slot(void **slot) {
  void *w = *slot;
  void *st = vi_trace(w);
  if (!st) {
    if (vi_lost(w, st)) {
      vi_note(slot, st);
    }
    return;
  }
  if (avant_header(st)->flags & AVANT_FLAG_FORWARDED) {
    vi_cand++;
  }
  if (avant_header(st)->flags & (AVANT_FLAG_YOUNG | AVANT_FLAG_FORWARDED)) {
    vi_note(slot, st);
  }
}

static void vi_t_object(void *p) {
  VI_EACH_SLOT(p, vi_all(p), slot, vi_t_slot(slot));
}

static void vi_t_root(void **slot) {
  (void)vi_trace(*slot);
}

static inline int vi_stale(void *p) {
  void *st = v_object(p);
  return st && (avant_header(st)->flags & AVANT_FLAG_FORWARDED);
}

static void vi_stale_root(void **slot) {
  vi_cand += (uint64_t)vi_stale(*slot);
}


/* The young blocks' objects that are not young (promoted in place, or
 * mature in a block young allocation reused): their lines, reached or
 * not (the lines are side state no page write shows). */
static void vi_t_block_object(AvantHeader *h, Block *b) {
  (void)b;
  if (!(h->flags & (AVANT_FLAG_YOUNG | AVANT_FLAG_FORWARDED)) && !vr_unreached(payload_of(h))) {
    vi_cand += sticky_why(payload_of(h)) != NULL;
  }
}

static void pg_set_range(uint64_t *m, const void *lo, size_t n) {
  uintptr_t off;
  size_t p;
  if (!n || !heap_offset(lo, &off)) {
    return;
  }
  for (p = (size_t)(off / PAGE_SIZE); p <= (size_t)((off + n - 1) / PAGE_SIZE); p++) {
    pg_set(m, p);
  }
}

/* T, incremental: 1 when it proved the whole check silent (pg_rec then
 * holds the new record), 0 when it found a candidate or could not read
 * the pagemap (nothing is left set). */
static int vi_sticky(void) {
  ThreadReg *t;
  size_t i;
  size_t pages;
  vb_ensure();
  pages = pg_ensure();
  if (pages > sd_map_cap) {
    sd_map_cap = pages;
    sd_map = gc_xrealloc(sd_map, sd_map_cap * sizeof(uint64_t));
  }
  /* The pages written since the clear (or, without one at this
   * collection, since the last): this collection's own writes. */
  if (!sd_read_dirty(gc_heap.base, pages, sd_map)) {
    return 0;
  }
  pg_build_hot(pg_recm, pages);
  vi_cand = 0;
  verify_each_root(vi_t_root, 1);
  while (gc_heap.work_n) {
    vi_t_object(verify_pop());
  }
  vi_sources(pages, vi_t_object);
  for (t = gc_heap.threads; t; t = t->next) {
    EACH_FRAME_SLOT(gc_thread_frames(t), slot, {
      vi_cand += (uint64_t)vi_stale(*slot);
      vi_cand += (uint64_t)vi_stale((void *)slot);
    });
  }
  gc_each_runtime_root(vi_stale_root);
  for (i = 0; i < gc_heap.vnoted_n; i++) {
    if (i + V_AHEAD < gc_heap.vnoted_n) {
      __builtin_prefetch(avant_header(gc_heap.vnoted[i + V_AHEAD]));
    }
    vi_cand += sticky_why(gc_heap.vnoted[i]) != NULL;
  }
  for (i = 0; i < gc_heap.young_blocks_n; i++) {
    Block *b = gc_heap.young_blocks[i];
    gc_foreach_block_object(b, vi_t_block_object);
    pg_set_range(pg_out, b->base, BLOCK_SIZE);
  }
  if (gc_heap.young_large_n) {
    LargeIter it;
    AvantHeader *lh;
    gc_large_iter_init(&it);
    while ((lh = gc_large_next(&it))) {
      if (lh->flags & AVANT_FLAG_YOUNG) {
        pg_set_range(pg_out, lh, gc_obj_total(lh));
      }
    }
  }
  if (!vi_cand) {
    /* What this check visited, and what this collection promoted (the
     * collector's noted list, followed to the copies): an object the
     * collector reached may be named by roots the young copy rewrote, and
     * vb_reach only says which objects may be passed over (adding one
     * passes over less). */
    vr_record(0);
    for (i = 0; vr_valid && i < gc_heap.noted_n; i++) {
      void *n = gc_noted_object((uint32_t)i);
      if (avant_header(n)->flags & AVANT_FLAG_FORWARDED) {
        n = gc_forward_of(avant_header(n));
      }
      (void)vb_set(vb_reach, n, 0);
    }
  }
  verify_clear_traced();
  if (vi_cand) {
    return 0;
  }
  {
    uint64_t *x = pg_rec;
    pg_rec = pg_out;
    pg_out = x;
  }
  v_rec_all = 0;
  return 1;
}

/* An incremental check found a candidate: the whole one runs now, and the
 * record is rebuilt by the next rebasing pass. */
static void vi_fallback(void) {
  gc_heap.v_fallback++;
  v_incr_now = 0;
  v_rec_all = 1;
}

void gc_verify_remembered(void) {
  gc_verify_consts();
  if (!(v_incr_now && vi_remembered())) {
    if (v_incr_now) {
      vi_fallback();
    }
    verify_remembered_whole();
  }
}

/* The noted strings (GcHeap.pstr, inline_check) against the collection
 * that runs now, after its trace (FULL: a full collection's mark; else a
 * young collection's trace and copy, called first by gc_verify_sticky),
 * before anything is freed: a string the trace reached (copied, promoted
 * or aged where it lies) holds a word nobody wrote, and the program stops; one
 * it did not reach is garbage and is forgotten; one that became old
 * without a trace (a retired budget promotes every young object where it
 * lies) waits for the next full collection. */
void gc_verify_poison_strings(int full) {
  uint32_t i;
  uint32_t k = 0;
  for (i = 0; i < gc_heap.pstr_n; i++) {
    void *p = gc_heap.pstr[i].obj;
    AvantHeader *h = avant_header(p);
    int reached;
    int decided = 1;
    if (full) {
      reached = full_marked(h);
    } else if (h->flags & AVANT_FLAG_FORWARDED) {
      reached = 1;
    } else if (h->flags & AVANT_FLAG_YOUNG) {
      /* Young after the trace: aged where it lies (SURVIVED, set by this
       * collection: a noted string is a new one, born without it), or
       * not reached. */
      reached = (h->flags & AVANT_FLAG_SURVIVED) != 0;
    } else {
      reached = (h->flags & AVANT_FLAG_MARKED) != 0;
      decided = reached;
    }
    if (reached) {
      fprintf(stderr, "avant gc verify:   the string at %p: size %u, payload word %u of %u holds the hole's poison\n", p,
              (unsigned)h->size, (unsigned)gc_heap.pstr[i].word, (unsigned)(h->size / sizeof(uint64_t)));
      gc_die("avant gc verify: a string the runtime made holds a word it did not write, and the program still holds it");
    }
    if (!decided) {
      gc_heap.pstr[k++] = gc_heap.pstr[i];
    }
  }
  gc_heap.pstr_n = k;
}

void gc_verify_sticky(void) {
  gc_verify_poison_strings(0);
  if (v_incr_now && vi_sticky()) {
    gc_heap.v_tincr++;
  } else {
    if (v_incr_now) {
      vi_fallback();
    }
    verify_sticky_whole();
  }
}

/* AVANT_GC_VERIFY after defragmentation: no reference the
 * program or the runtime can still use names a block about to be
 * freed: root slots, pins, the remembered set and the fields of marked
 * objects. (It once also read every word of the
 * collecting thread's stack, a conservative cross-check that reported
 * dead copies once the stack-named blocks' exclusion was off; a C local that
 * is used after the collection is now caught when it is used: the freed blocks
 * are quarantined, gc_quarantine_block.) */
static void verify_defrag_word(void *w, const char *where, void *at) {
  Block *b = block_of(w);
  Block *hb = w ? block_of((uint8_t *)w - sizeof(AvantHeader)) : NULL;
  void *start = gc_object_payload(w, NULL, NULL);
  /* A word that names an object is judged by the object's block, the
   * block of its header: the payload of an empty object that ends a
   * block is the next block's first byte, and that next
   * block is a real neighbour in the reservation, not a stranger. A
   * word that names no object keeps the two-block test. */
  if (start) {
    Block *ob = block_of(avant_header(start));
    if (!(ob && gc_block_set_has(&gc_heap.def_release, ob))) {
      return;
    }
  } else if (!(b && gc_block_set_has(&gc_heap.def_release, b)) &&
             !(hb && gc_block_set_has(&gc_heap.def_release, hb))) {
    return;
  }
  v_defrag_reports++;
  fprintf(stderr,
          "avant gc verify: %s %p names %p in a mature block defragmentation "
          "is freeing (object %p moved to %p) coll=%llu\n",
          where, at, w, start, start ? gc_forwarded(start) : NULL,
          (unsigned long long)avant_g_stats.collections);
}

static void verify_defrag_fields(AvantHeader *h, Block *b) {
  void *p;
  /* A moved object (forwarded: its fields are read in its copy) and the
   * blocks being freed are not holders. */
  if (!full_marked(h) || (h->flags & AVANT_FLAG_FORWARDED) ||
      (b && gc_block_set_has(&gc_heap.def_release, b))) {
    return;
  }
  p = payload_of(h);
  EACH_REF_SLOT_WALK(p, slot, { verify_defrag_word(*slot, "field", (void *)slot); });
}

static void verify_defrag_tls(void **slot) {
  verify_defrag_word(*slot, "runtime TLS slot", (void *)slot);
}

void gc_verify_defrag(void) {
  ThreadReg *t;
  Block *b;
  LargeIter it;
  AvantHeader *lh;
  uint32_t i;
  pthread_mutex_lock(&gc_heap.threads_mu);
  for (t = gc_heap.threads; t; t = t->next) {
    EACH_FRAME_SLOT(gc_thread_frames(t), slot, { verify_defrag_word(*slot, "root slot", (void *)slot); });
  }
  pthread_mutex_unlock(&gc_heap.threads_mu);
  for (PinEnt *pe = gc_heap.pins; pe; pe = pe->next) {
    verify_defrag_word(pe->payload, "pin", (void *)pe);
  }
  EACH_TASK_ROOT(slot, verify_defrag_word(*slot, "task root", (void *)slot));
  /* A remembered entry may name a dead object (full collections do not
   * scrub the set, and the young copy skips an entry whose block is
   * gone); only a live one that moved must have been rewritten. */
  for (i = 0; i < gc_heap.rem_n; i++) {
    void *obj = gc_heap.remset[i];
    Block *rb = obj ? block_of(avant_header(obj)) : NULL;
    if (rb && gc_block_set_has(&gc_heap.def_release, rb) && gc_is_heap_payload(obj, NULL, NULL) &&
        full_marked(avant_header(obj))) {
      verify_defrag_word(obj, "remembered entry", (void *)&gc_heap.remset[i]);
    }
  }
  gc_each_runtime_root(verify_defrag_tls);
  for (b = gc_heap.space[SPACE_MATURE].list; b; b = b->next) {
    gc_foreach_block_object(b, verify_defrag_fields);
  }
  gc_large_iter_init(&it);
  while ((lh = gc_large_next(&it))) {
    verify_defrag_fields(lh, NULL);
  }
}

/* The on-use half of the lost-reference check (see
 * verify_lost above). Under AVANT_GC_VERIFY a block a collection frees
 * (an evacuated young block, a young block the sweep left empty, a
 * block defragmentation evacuated or a full sweep freed) is out of use
 * as usual (in_use 0: no lookup finds it, no list holds it) but it is
 * not reused: it is made PROT_NONE and kept on gc_heap.quarantine
 * (Block.clean QUARANTINED) until the next collection begins
 * (gc_quarantine_release), which opens it and frees it as the
 * collection would have. Correct code never touches a freed block's
 * memory; a C local that still names an object there faults, and the
 * handler below reports the address and the collection that freed it,
 * opens that block (QUARANTINE_OPENED) and returns, so the access is
 * retried and the program continues (the old bytes are still there, or
 * the stress mode's poison). A fault anywhere else goes to the action
 * that was installed before. Every freed block is held (at most 4,096
 * once were, and past them a freed block was
 * reused at once, unchecked); a refused mprotect (the mapping-count
 * limit) leaves a block held but open, and is counted
 * (verify_unprotected in the stats line), so a run never checks less
 * silently.
 * Freed lines in blocks that keep live ones cannot be protected (a line
 * is 256 bytes); instead the young sweep holds such blocks back from the
 * young allocator until the next collection begins, so the precise half
 * still finds a reference to a dead object's lines naming freed memory.
 * Freed large runs are not quarantined (their reuse is page-run based;
 * the precise half reports a reference that names one). */
#define QUARANTINED 2
#define QUARANTINE_OPENED 3
#define QUARANTINE_HELD 4

static struct sigaction quarantine_old;
static int quarantine_installed;

static void quarantine_write_hex(char *buf, size_t *n, uint64_t v) {
  static const char dig[] = "0123456789abcdef";
  char tmp[16];
  int k = 0;
  buf[(*n)++] = '0';
  buf[(*n)++] = 'x';
  do {
    tmp[k++] = dig[v & 15];
    v >>= 4;
  } while (v && k < 16);
  while (k) {
    buf[(*n)++] = tmp[--k];
  }
}

static void quarantine_write_dec(char *buf, size_t *n, uint64_t v) {
  char tmp[24];
  int k = 0;
  do {
    tmp[k++] = (char)('0' + v % 10);
    v /= 10;
  } while (v && k < 24);
  while (k) {
    buf[(*n)++] = tmp[--k];
  }
}

static void quarantine_write_str(char *buf, size_t *n, const char *s) {
  while (*s) {
    buf[(*n)++] = *s++;
  }
}

static void quarantine_report(void *addr, uint64_t coll, const char *what, const char *why) {
  if (gc_heap.verify_lost++ < 32) {
    char buf[320];
    size_t n = 0;
    quarantine_write_str(buf, &n, "avant gc verify: lost reference: access to ");
    quarantine_write_hex(buf, &n, (uint64_t)(uintptr_t)addr);
    quarantine_write_str(buf, &n, what);
    quarantine_write_dec(buf, &n, coll);
    quarantine_write_str(buf, &n, why);
    (void)!write(2, buf, n);
  }
}

static const char *const quarantine_across = " (a reference kept outside the roots across a collection)\n";

/* Only async-signal-safe calls: write, mprotect, sigaction. */
static void quarantine_on_fault(int sig, siginfo_t *si, void *uc) {
  uintptr_t off;
  void *addr = si ? si->si_addr : NULL;
  uint32_t i;
  (void)uc;
  for (i = 0; addr && i < gc_heap.held_runs_n; i++) {
    struct GcHeldRun *r = &gc_heap.held_runs[i];
    if (r->state == QUARANTINED && (uint8_t *)addr >= r->lo && (uint8_t *)addr < r->hi) {
      if (r->drop == 1) {
        quarantine_report(addr, r->coll, " in a Buf's storage that a growth replaced after coll=",
                          " (a pointer from avant_buf_bytes kept across a growth of its Buf: call avant_buf_bytes again after anything that may grow it)\n");
      } else if (r->drop) {
        quarantine_report(addr, r->coll, " in a runtime buffer that a growth replaced after coll=",
                          " (a pointer into the old buffer kept across its growth)\n");
      } else {
        quarantine_report(addr, r->coll, " in a large run freed at coll=", quarantine_across);
      }
      r->state = QUARANTINE_OPENED;
      if (mprotect(r->lo, (size_t)(r->hi - r->lo), PROT_READ | PROT_WRITE) == 0) {
        return;
      }
    }
  }
  if (addr && heap_offset(addr, &off) && gc_heap.chunks[off >> CHUNK_SHIFT].kind == CHUNK_SMALL) {
    Block *b = &gc_heap.blocks[off >> BLOCK_SHIFT];
    if (b->clean == QUARANTINED) {
      quarantine_report(addr, b->idle, " in a block freed at coll=", quarantine_across);
      b->clean = QUARANTINE_OPENED;
      if (mprotect(b->base, BLOCK_SIZE, PROT_READ | PROT_WRITE) == 0) {
        return;
      }
    }
  }
  sigaction(sig, &quarantine_old, NULL);
}

static void quarantine_install(void) {
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_sigaction = quarantine_on_fault;
  /* On the thread's signal stack (avant_stack.c) when it has one, so a
   * stack overflow reaches the handler under the verifier too. */
  sa.sa_flags = SA_SIGINFO | SA_NODEFER | SA_ONSTACK;
  sigemptyset(&sa.sa_mask);
  if (sigaction(SIGSEGV, &sa, &quarantine_old) == 0) {
    quarantine_installed = 1;
  }
}

/* B leaves use (gc_cache_or_free_block, before its cache-or-give). 1:
 * it is quarantined, and gc_quarantine_release frees it later (every
 * caller frees blocks inside a collection). */
int gc_quarantine_block(Block *b) {
  if (!gc_heap.set.verify) {
    return 0;
  }
  if (!quarantine_installed) {
    quarantine_install();
    if (!quarantine_installed) {
      return 0;
    }
  }
  /* idle names the collection that freed the block while it is held
   * (gc_block_give sets it again). It is protected when the collection
   * ends (gc_quarantine_seal): the collection itself still reads the
   * headers of objects it moved out of it (gc_clear_noted). */
  b->idle = avant_g_stats.collections;
  b->clean = QUARANTINE_HELD;
  b->next = gc_heap.quarantine;
  gc_heap.quarantine = b;
  gc_heap.quarantine_n++;
  if (gc_heap.quarantine_n > gc_heap.v_held_blocks_max) {
    gc_heap.v_held_blocks_max = gc_heap.quarantine_n;
  }
  return 1;
}

/* A dead large object's run (gc_release_large, gc_sweep_large): its
 * start bit is cleared (no lookup finds it) and its pages stay allocated,
 * protected whole at the collection's end (the large space's iterator
 * steps over a run without its start bit by the page table, never its
 * header; the first page once stayed open), until
 * the next collection begins. 1: held. */
int gc_quarantine_run(AvantHeader *h) {
  uint8_t *base;
  struct GcHeldRun *r;
  if (!gc_heap.set.verify) {
    return 0;
  }
  if (gc_heap.held_runs_n == gc_heap.held_runs_cap) {
    uint32_t cap = gc_heap.held_runs_cap ? gc_heap.held_runs_cap * 2 : 256;
    struct GcHeldRun *nr = realloc(gc_heap.held_runs, (size_t)cap * sizeof *nr);
    if (!nr) {
      gc_heap.v_unprotected++;
      return 0;
    }
    gc_heap.held_runs = nr;
    gc_heap.held_runs_cap = cap;
  }
  if (!quarantine_installed) {
    quarantine_install();
    if (!quarantine_installed) {
      return 0;
    }
  }
  base = (uint8_t *)h - 8;
  start_bit_set(h, 0);
  r = &gc_heap.held_runs[gc_heap.held_runs_n++];
  r->h = h;
  r->lo = base;
  r->hi = base + gc_large_bytes(h);
  r->state = QUARANTINE_HELD;
  r->drop = 0;
  r->coll = avant_g_stats.collections;
  if (gc_heap.held_runs_n > gc_heap.v_held_runs_max) {
    gc_heap.v_held_runs_max = gc_heap.held_runs_n;
  }
  return 1;
}

/* A growth dropped the large buffer H outside a collection
 * (avant_gc_large_drop) and gc_release_large held
 * it: it is protected now, not at the next collection's end, so a C
 * pointer into it (avant_buf_bytes' result kept across the growth, DROP
 * 1, or any runtime pointer into the old buffer, DROP 2) faults at its
 * first use and is reported. It goes back when the next collection
 * begins, as every held run does. */
void gc_quarantine_drop_seal(AvantHeader *h, int drop) {
  uint32_t i = gc_heap.held_runs_n;
  while (i > 0) {
    struct GcHeldRun *r = &gc_heap.held_runs[--i];
    if (r->h == h) {
      r->drop = drop;
      if (r->state == QUARANTINE_HELD && r->hi > r->lo) {
        if (mprotect(r->lo, (size_t)(r->hi - r->lo), PROT_NONE) == 0) {
          r->state = QUARANTINED;
        } else {
          gc_heap.v_unprotected++;
        }
      }
      return;
    }
  }
}

/* At the end of a collection: the blocks and runs it freed become
 * PROT_NONE (a refused mprotect leaves one held, unprotected, until the
 * release). */
void gc_quarantine_seal(void) {
  Block *b;
  uint32_t i;
  for (i = 0; i < gc_heap.held_runs_n; i++) {
    struct GcHeldRun *r = &gc_heap.held_runs[i];
    if (r->state == QUARANTINE_HELD && r->hi > r->lo) {
      if (mprotect(r->lo, (size_t)(r->hi - r->lo), PROT_NONE) == 0) {
        r->state = QUARANTINED;
      } else {
        gc_heap.v_unprotected++;
      }
    }
  }
  for (b = gc_heap.quarantine; b; b = b->next) {
    if (b->clean == QUARANTINE_HELD) {
      if (mprotect(b->base, BLOCK_SIZE, PROT_NONE) == 0) {
        b->clean = QUARANTINED;
      } else {
        gc_heap.v_unprotected++;
      }
    }
  }
}

/* The lines the last young sweep freed in the blocks it held back
 * (gc_heap.verify_holes, AVANT_GC_VERIFY=1): each was filled with
 * GC_POISON by the sweep and nothing may take it before the next
 * collection begins, so a byte that is not the poison is a write to an
 * object that died at that collection, through a reference kept where
 * no collection saw it (a C local, a register, a frame slot left out of
 * its record). A freed block is held PROT_NONE and faults at such a
 * write, and so does a page of freed lines alone (gc_verify_hold_pages,
 * opened here first); a freed line on a page with a live line cannot be,
 * so it is read here. Stops the program at the first such line. */
/* The pages of each held block that hold only lines the sweep freed
 * (gc_verify_hold_pages): one bit a page, by the block's place in
 * gc_heap.verify_holes. */
static uint8_t *held_pages;
static uint32_t held_pages_cap;
#define LINES_PER_PAGE (PAGE_SIZE / LINE_SIZE)

/* AVANT_GC_VERIFY=1, at the young sweep that holds block B back (its
 * place I in gc_heap.verify_holes; LO to HI the lines it swept): every
 * page whose lines all lie in that range and are all free is made
 * PROT_NONE until the block is released (gc_verify_held_check), so a
 * read through a reference to an object that died there faults at once,
 * where the poison check sees only a write, and that only at the next
 * collection. A page that keeps a live line stays open: its freed lines
 * are checked for writes as before. */
/* mprotect each run of the pages BITS names in block B; returns the pages
 * whose run the call took. */
static uint8_t held_pages_protect(const Block *b, uint8_t bits, int prot) {
  uint8_t done = 0;
  int pg = 0;
  while (pg < LINES_PER_BLOCK / LINES_PER_PAGE) {
    int end;
    if (!(bits & (1u << pg))) {
      pg++;
      continue;
    }
    for (end = pg; end < LINES_PER_BLOCK / LINES_PER_PAGE && (bits & (1u << end)); end++) {
    }
    if (mprotect(b->base + (size_t)pg * PAGE_SIZE, (size_t)(end - pg) * PAGE_SIZE, prot) == 0) {
      done = (uint8_t)(done | (((1u << end) - 1u) & ~((1u << pg) - 1u)));
    }
    pg = end;
  }
  return done;
}

void gc_verify_hold_pages(Block *b, uint32_t i, int lo, int hi) {
  int pg;
  uint8_t bits = 0;
  if (i >= held_pages_cap) {
    uint32_t n = held_pages_cap ? held_pages_cap * 2 : 64;
    while (n <= i) {
      n *= 2;
    }
    held_pages = gc_xrealloc(held_pages, (size_t)n);
    held_pages_cap = n;
  }
  for (pg = 0; pg < LINES_PER_BLOCK / LINES_PER_PAGE; pg++) {
    int l0 = pg * LINES_PER_PAGE;
    int l;
    if (l0 < lo || l0 + LINES_PER_PAGE > hi) {
      continue;
    }
    for (l = l0; l < l0 + LINES_PER_PAGE && !line_live(b, l); l++) {
    }
    if (l == l0 + LINES_PER_PAGE) {
      bits = (uint8_t)(bits | (1u << pg));
    }
  }
  /* One call for each run of such pages. */
  held_pages[i] = held_pages_protect(b, bits, PROT_NONE);
}

static void gc_verify_held_check(void) {
  uint32_t i;
  for (i = 0; i < gc_heap.verify_holes_n; i++) {
    const Block *b = gc_heap.verify_holes[i];
    int l;
    if (i < held_pages_cap && held_pages[i]) {
      (void)held_pages_protect(b, held_pages[i], PROT_READ | PROT_WRITE);
      held_pages[i] = 0;
    }
    for (l = gc_heap.verify_holes_range[i][0]; l < gc_heap.verify_holes_range[i][1]; l++) {
      const uint64_t *w = (const uint64_t *)(b->base + (size_t)l * LINE_SIZE);
      size_t k;
      if (line_live(b, l)) {
        continue;
      }
      for (k = 0; k < LINE_SIZE / sizeof(uint64_t); k++) {
        if (w[k] != GC_POISON_WORD) {
          fprintf(stderr,
                  "avant gc verify: lost reference: a write at %p to a line freed at coll=%llu "
                  "(a reference kept outside the roots across a collection)\n",
                  (const void *)(w + k), (unsigned long long)avant_g_stats.collections);
          gc_die("avant gc verify: a freed young line was written after the collection that freed it");
        }
      }
    }
  }
}

/* The held blocks checked (gc_verify_held_check) and let go: each is an
 * ordinary block again, the young allocator's hole source from the next
 * gc_quarantine_release on, or a full collection's to sweep. */
void gc_verify_held_lines(void) {
  uint32_t i;
  gc_verify_held_check();
  for (i = 0; i < gc_heap.verify_holes_n; i++) {
    if (gc_heap.verify_holes[i]->kept == VERIFY_HELD) {
      gc_heap.verify_holes[i]->kept = 0;
    }
  }
  gc_heap.verify_holes_n = 0;
}

/* At the start of a collection: every held block is opened and freed,
 * and the blocks with lines the last young sweep freed become the young
 * allocator's holes (avant_gc_sticky.c holds them back under
 * AVANT_GC_VERIFY). */
void gc_quarantine_release(void) {
  Block *b = gc_heap.quarantine;
  uint32_t i;
  uint32_t n = gc_heap.verify_holes_n;
  gc_verify_held_lines();
  for (i = 0; i < n; i++) {
    gc_sticky_push(&gc_heap.part_blocks, &gc_heap.part_blocks_n, &gc_heap.part_blocks_cap,
                   gc_heap.verify_holes[i]);
  }
  for (i = 0; i < gc_heap.held_runs_n; i++) {
    struct GcHeldRun *r = &gc_heap.held_runs[i];
    if (r->state == QUARANTINED) {
      mprotect(r->lo, (size_t)(r->hi - r->lo), PROT_READ | PROT_WRITE);
    }
    gc_large_give_held(r->h);
  }
  gc_heap.held_runs_n = 0;
  gc_heap.quarantine = NULL;
  gc_heap.quarantine_n = 0;
  while (b) {
    Block *next = b->next;
    if (b->clean == QUARANTINED) {
      mprotect(b->base, BLOCK_SIZE, PROT_READ | PROT_WRITE);
    }
    b->clean = 0;
    gc_free_block_now(b);
    b = next;
  }
}

/* The eager comparison of the late start bits (avant_gc_alloc.c, "Late
 * start bits"). Every allocation used to set its object's start bit;
 * now an unshared module's inline
 * path sets none, and the runtime sets a young object's bit when a
 * collection promotes it or a lookup needs its block's. A bit set where
 * no object starts makes a lookup trust a word that is not a header, and
 * a live object left without one is invisible to every lookup, walk and
 * sweep that reads the bits: so under AVANT_GC_VERIFY=1 the bits the
 * eager path would have set are kept beside the real ones
 * (gc_heap.veager, one bit per granule as gc_heap.starts: written by
 * gc_verify_starts_note for every object of the inline path when its
 * run is counted, inline_walk, which reads only the bytes the path
 * bumped since the last sync; a C allocation sets its real bit itself)
 * and compared with what the late path does, at every collection:
 *
 *   gc_verify_starts_begin    before the collection: every object of
 *       every noted run (its headers walked end to end, a filler passed
 *       over) is one the eager path marked, and every eager bit that
 *       has no real one lies in a run (so a lookup's build would set
 *       it). A block object whose size was changed in place other than
 *       by avant_gc_shrink stops the program here. Then the young
 *       blocks' real start words are saved and the eager ones put in
 *       their place while the verifier's own checks run
 *       (gc_verify_begin, gc_verify_remembered, gc_verify_lost: they
 *       read every object, as they did when every allocation set its
 *       bit), and
 *   gc_verify_starts_resume   puts the real ones back, so the collection
 *       starts from the bits the program left, not from ones a check
 *       built for it (gc_verify_starts_eager does both, and does the
 *       same around gc_verify_sticky, whose lookups after a young
 *       collection's trace would otherwise build every block that holds
 *       a survivor);
 *   gc_verify_starts_end      when a young collection has ended (after
 *       gc_clear_noted) and when a full collection has marked: every bit
 *       the collection set since it began is an eager one, and every
 *       object of the cycle that survived where it lies (no longer
 *       young, not moved, in a live line) has its bit. Then the eager
 *       bits of those blocks are cleared: they describe one cycle's
 *       allocations.
 * The program stops at the first difference. */
static inline uint64_t veager_word(uint64_t w) {
  return w < gc_heap.veager_n ? gc_heap.veager[w] : 0;
}

void gc_verify_starts_note(const uint8_t *header) {
  uint64_t g = granule_of(header);
  uint64_t w = g >> 6;
  if (w >= gc_heap.veager_n) {
    uint64_t need = gc_heap.committed >> 9;
    gc_heap.veager = gc_xrealloc(gc_heap.veager, (size_t)need * sizeof(uint64_t));
    memset(gc_heap.veager + gc_heap.veager_n, 0, (size_t)(need - gc_heap.veager_n) * sizeof(uint64_t));
    gc_heap.veager_n = need;
  }
  gc_heap.veager[w] |= 1ULL << (g & 63);
}

/* Block B's first start word, as an index of gc_heap.starts (and of the
 * eager bits). */
static inline uint64_t block_start_word(const Block *b) {
  return (uint64_t)(b->base - gc_heap.base) >> 9;
}

void gc_verify_starts_begin(void) {
  uint32_t n = gc_heap.young_blocks_n;
  uint64_t in_runs = 0;
  uint64_t missing = 0;
  uint32_t i;
  int w;
  for (i = 0; i < gc_heap.lazy_n; i++) {
    const uint8_t *p = gc_heap.lazy[i].lo;
    const uint8_t *hi = gc_heap.lazy[i].hi;
    while (p < hi) {
      const AvantHeader *h = (const AvantHeader *)p;
      uint64_t g = granule_of(p);
      /* A filler (avant_gc_shrink: no HEAP flag) is passed over. */
      if (h->flags & AVANT_FLAG_HEAP) {
        /* An object C allocated in the hole has its own bit; one the
         * inline path allocated is an eager one. */
        if (!start_bit_at(p)) {
          if (!((veager_word(g >> 6) >> (g & 63)) & 1ULL)) {
            gc_die("avant gc verify: start bits: a late run names an address where no object was allocated");
          }
          in_runs++;
        }
      }
      p += gc_obj_total(h);
    }
    if (p != hi) {
      gc_die("avant gc verify: start bits: a late run does not end at an object's end");
    }
  }
  for (i = 0; i < n; i++) {
    const Block *b = gc_heap.young_blocks[i];
    uint64_t w0 = block_start_word(b);
    for (w = 0; w < START_WORDS; w++) {
      missing += (uint64_t)__builtin_popcountll(veager_word(w0 + (uint64_t)w) & ~b->start[w]);
    }
  }
  if (missing != in_runs) {
    gc_die("avant gc verify: start bits: a young object has no start bit and lies in no late run");
  }
  if ((uint64_t)n * START_WORDS > gc_heap.vsaved_n) {
    gc_heap.vsaved_n = (uint64_t)n * START_WORDS * 2;
    gc_heap.vsaved = gc_xrealloc(gc_heap.vsaved, (size_t)gc_heap.vsaved_n * sizeof(uint64_t));
    gc_heap.vtmp = gc_xrealloc(gc_heap.vtmp, (size_t)gc_heap.vsaved_n * sizeof(uint64_t));
  }
  if (n > gc_heap.vblocks_cap) {
    gc_heap.vblocks_cap = n * 2;
    gc_heap.vblocks = gc_xrealloc(gc_heap.vblocks, (size_t)gc_heap.vblocks_cap * sizeof(Block *));
  }
  if (n) {
    memcpy(gc_heap.vblocks, gc_heap.young_blocks, (size_t)n * sizeof(Block *));
  }
  gc_heap.vblocks_n = n;
  /* The bits as the collection finds them: gc_verify_starts_end compares
   * with them. */
  for (i = 0; i < n; i++) {
    memcpy(gc_heap.vsaved + (size_t)i * START_WORDS, gc_heap.vblocks[i]->start, START_WORDS * sizeof(uint64_t));
  }
  gc_verify_starts_eager(1);
}

void gc_verify_starts_resume(void) {
  gc_verify_starts_eager(0);
}

/* ON: the young blocks' real start words are put aside and the eager
 * ones or-ed into their place, and the late runs are hidden, for a pass
 * of the verifier's own (the checks before a collection; gc_verify_sticky
 * after a young collection's trace and copy): it reads every object of
 * the cycle as it did when every allocation set its bit, and its lookups
 * build no block. Off: the real words and the runs are back as they
 * were, so that what the collection itself set, and failed to set, is
 * what gc_verify_starts_end reads. */
void gc_verify_starts_eager(int on) {
  uint32_t i;
  int w;
  if (on) {
    if (gc_heap.vswapped) {
      return;
    }
    for (i = 0; i < gc_heap.vblocks_n; i++) {
      Block *b = gc_heap.vblocks[i];
      uint64_t w0 = block_start_word(b);
      memcpy(gc_heap.vtmp + (size_t)i * START_WORDS, b->start, START_WORDS * sizeof(uint64_t));
      for (w = 0; w < START_WORDS; w++) {
        b->start[w] |= veager_word(w0 + (uint64_t)w);
      }
    }
    gc_heap.vlazy_open = gc_heap.lazy_open;
    gc_heap.lazy_open = 0;
    gc_heap.vswapped = 1;
    return;
  }
  if (!gc_heap.vswapped) {
    return;
  }
  for (i = 0; i < gc_heap.vblocks_n; i++) {
    memcpy(gc_heap.vblocks[i]->start, gc_heap.vtmp + (size_t)i * START_WORDS, START_WORDS * sizeof(uint64_t));
  }
  gc_heap.lazy_open = gc_heap.vlazy_open;
  gc_heap.vswapped = 0;
}

void gc_verify_starts_end(void) {
  uint32_t i;
  int w;
  for (i = 0; i < gc_heap.vblocks_n; i++) {
    const Block *b = gc_heap.vblocks[i];
    uint64_t w0 = block_start_word(b);
    /* A block the collection freed has nothing to compare (it is not
     * taken again before the collection ends). */
    for (w = 0; b->in_use && w < START_WORDS; w++) {
      uint64_t e = veager_word(w0 + (uint64_t)w);
      uint64_t now = b->start[w];
      uint64_t was = gc_heap.vsaved[(size_t)i * START_WORDS + (size_t)w];
      if ((now & ~was) & ~e) {
        gc_die("avant gc verify: start bits: a collection set a start bit where no object was allocated");
      }
      while (e) {
        int bit = __builtin_ctzll(e);
        size_t off = ((size_t)w * 64 + (size_t)bit) * 8;
        const AvantHeader *h = (const AvantHeader *)(b->base + off);
        e &= e - 1;
        if (line_live(b, (int)(off >> LINE_SHIFT)) && !(h->flags & (AVANT_FLAG_YOUNG | AVANT_FLAG_FORWARDED)) &&
            !((now >> bit) & 1ULL)) {
          gc_die("avant gc verify: start bits: an object that survived a collection in place has no start bit");
        }
      }
    }
    if (w0 < gc_heap.veager_n) {
      memset(gc_heap.veager + w0, 0, START_WORDS * sizeof(uint64_t));
    }
  }
  gc_heap.vblocks_n = 0;
}

/* The proof's oracle (the proof is
 * avant_gc_proof.c's). Under AVANT_GC_VERIFY=1 the verifier keeps, from
 * the end of each full collection, what the proof only argues about: the
 * old objects (vp_old: every object the collection marked, one bit a
 * granule at its header), every object that was not young then (vp_all:
 * also the dead ones a live line kept), and a copy of every old object's
 * payload at its own offset (vp_shadow). Against them it checks
 *
 *   the log, at every collection's start: a holder logged since the last
 *   check must have been logged before its first store into a word that
 *   held a reference, that is, the log has every reference the copy has
 *   in the holder (vp_holder: "logged after its store" names the holder,
 *   the word and the reference the copy holds there; the barrier's slow
 *   call makes the same test as it logs, gc_verify_proof_logging, where
 *   the late barrier's caller is still on the stack);
 *
 *   the stores, at every full collection's start, at the program's exit
 *   and wherever the proof holds: an old object that is not logged holds
 *   every reference the copy holds (vp_unlogged: "a reference was
 *   overwritten with no barrier before the store" names the holder, the
 *   word and the lost referent). This is the check that finds a store
 *   path the barrier's slow call does not see, in generated code or in
 *   runtime C, whether or not a complete collection follows it;
 *
 *   the conclusion, at every collection's start where the proof holds
 *   (young or full, asked for or not: gc_proof_check is evaluated at
 *   each): the trace from the roots alone, with no remembered set, must
 *   reach every old object (vp_reach: "an old object is unreachable"
 *   names it and the holders that named it at the last full collection),
 *   and no object that is not young may exist that was not there at the
 *   last full collection (an object promoted or born old that the proof
 *   did not notice).
 *
 * Each report stops the program (gc_die). Nothing is checked in a
 * program with threads or without a young generation (the proof never
 * holds there and nothing is logged). Before the first full collection
 * the three sets are empty: no object is old. */
static uint64_t *vp_old;
static uint64_t *vp_all;
static size_t vp_words;
static uint8_t *vp_shadow;
static size_t vp_shadow_len;
/* The holders and the log words the log check has read. */
static uint32_t vp_holders_seen;
static uint32_t vp_log_seen;
/* The proof holds for the old objects while objects became old since the
 * last full collection (the sticky full collection's start): those are
 * expected. */
static int vp_grown;

static inline int vp_bit(const uint64_t *bits, const AvantHeader *h) {
  uint64_t g = granule_of(h);
  return (size_t)(g >> 6) < vp_words && ((bits[g >> 6] >> (g & 63)) & 1ULL);
}

static inline void vp_bit_set(uint64_t *bits, const AvantHeader *h) {
  uint64_t g = granule_of(h);
  bits[g >> 6] |= 1ULL << (g & 63);
}

static inline void *vp_shadow_word(void **slot) {
  size_t off = (size_t)((uint8_t *)slot - (uint8_t *)gc_heap.base);
  void *v;
  memcpy(&v, vp_shadow + off, sizeof v);
  return v;
}

/* Does the copy's word V name an old object (it did at the last full
 * collection: a field's word is null, a static address or a start)? A
 * reference to an object that was young then is not the proof's: the log
 * holds only references to objects that are not young, and after a trace
 * that left the young generation young a remembered holder's copy names
 * young objects. */
static inline int vp_heap_ref(void *v) {
  uintptr_t off = (uintptr_t)v - (uintptr_t)gc_heap.base - sizeof(AvantHeader);
  return off < vp_shadow_len && vp_bit(vp_old, (const AvantHeader *)((uint8_t *)v - sizeof(AvantHeader)));
}

static void vp_describe(const char *what, void *p) {
  const AvantHeader *h = avant_header(p);
  fprintf(stderr, "avant gc verify: proof:   %s %p type %u size %u flags %#x\n", what, p, (unsigned)h->type_id,
          (unsigned)h->size, (unsigned)h->flags);
}

static void vp_rebase_one(AvantHeader *h, Block *b) {
  (void)b;
  if (!(h->flags & AVANT_FLAG_HEAP) || (h->flags & AVANT_FLAG_YOUNG)) {
    return;
  }
  vp_bit_set(vp_all, h);
  if (!full_marked(h)) {
    return;
  }
  vp_bit_set(vp_old, h);
  if (h->type_id != AVANT_TYPE_BYTES) {
    size_t off = (size_t)((uint8_t *)payload_of(h) - (uint8_t *)gc_heap.base);
    memcpy(vp_shadow + off, payload_of(h), (size_t)h->size);
  }
}

/* A full collection ended (gc_proof_full_end): the three sets are taken
 * again. */
void gc_verify_proof_rebase(void) {
  size_t words = (size_t)(((gc_heap.committed >> 3) + 63) / 64);
  LargeIter it;
  AvantHeader *lh;
  vp_holders_seen = 0;
  vp_log_seen = 0;
  if (vp_shadow) {
    munmap(vp_shadow, vp_shadow_len);
    vp_shadow = NULL;
    vp_shadow_len = 0;
  }
  if (gc_heap.proof.broken >= PROOF_THREADS) {
    vp_words = 0;
    return;
  }
  vp_old = gc_xrealloc(vp_old, words * sizeof(uint64_t));
  vp_all = gc_xrealloc(vp_all, words * sizeof(uint64_t));
  memset(vp_old, 0, words * sizeof(uint64_t));
  memset(vp_all, 0, words * sizeof(uint64_t));
  vp_words = words;
  vp_shadow_len = (size_t)gc_heap.committed;
  vp_shadow = mmap(NULL, vp_shadow_len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (vp_shadow == MAP_FAILED) {
    gc_stop("avant gc verify: proof: no memory for the copy of the old objects");
  }
  EACH_MATURE_BLOCK(mb, { gc_foreach_block_object(mb, vp_rebase_one); });
  gc_large_iter_init(&it);
  while ((lh = gc_large_next(&it))) {
    vp_rebase_one(lh, NULL);
  }
}

/* An old large object is freed outside a collection (avant_gc_large_drop):
 * it leaves the sets, so an object at its address later is not taken for
 * it. */
void gc_verify_proof_gone(AvantHeader *h) {
  uint64_t g = granule_of(h);
  if ((size_t)(g >> 6) < vp_words) {
    vp_old[g >> 6] &= ~(1ULL << (g & 63));
    vp_all[g >> 6] &= ~(1ULL << (g & 63));
  }
}

/* The log check of one holder H whose entries are the log's words
 * [*J, ...), in the order the log walked H's reference words: a word
 * that held a reference at the last full collection (the copy) must have
 * an entry with that reference, or the holder was logged after a store
 * into the word. A word the copy has empty may have an entry (a
 * reference stored into an empty word before the holder was logged, as a
 * fill in progress does, removes nothing; the check then asks that it
 * stay, which is on the safe side). A holder that was not old at the last
 * full collection (promoted since) has no copy: its entries are passed
 * over. */
static void vp_holder(void *hp, uint32_t *j) {
  const GcProof *p = &gc_heap.proof;
  const AvantHeader *h = avant_header(hp);
  const uint8_t *lo = (const uint8_t *)hp;
  const uint8_t *hi = lo + h->size;
  uint32_t k = *j;
  if (vp_bit(vp_old, h)) {
    EACH_REF_SLOT(hp, slot, {
      void *sv = vp_shadow_word(slot);
      int has = k + 1 < p->log_n && p->log[k] == (void *)slot;
      if (vp_heap_ref(sv) && (!has || p->log[k + 1] != sv)) {
        fprintf(stderr,
                "avant gc verify: proof: a holder was logged after its store: word +%ld held %p at the last full "
                "collection, the log has %p there, before coll=%llu\n",
                (long)((const uint8_t *)slot - lo), sv, has ? p->log[k + 1] : NULL,
                (unsigned long long)avant_g_stats.collections);
        vp_describe("holder", hp);
        vp_describe("referent", sv);
        gc_die("avant gc verify: proof: the log does not hold a holder's references as they were");
      }
      if (has) {
        k += 2;
      }
    });
  }
  while (k + 1 < p->log_n && (const uint8_t *)p->log[k] >= lo && (const uint8_t *)p->log[k] < hi) {
    k += 2;
  }
  *j = k;
}

/* An old object that is not logged holds what the copy holds. */
static void vp_unlogged(AvantHeader *h, Block *b) {
  void *hp = payload_of(h);
  (void)b;
  if (!vp_bit(vp_old, h) || (h->flags & AVANT_FLAG_LOGGED) || h->type_id == AVANT_TYPE_BYTES) {
    return;
  }
  EACH_REF_SLOT(hp, slot, {
    void *sv = vp_shadow_word(slot);
    if (vp_heap_ref(sv) && *slot != sv) {
      fprintf(stderr,
              "avant gc verify: proof: a reference was overwritten with no barrier before the store: word +%ld held "
              "%p at the last full collection and holds %p, before coll=%llu\n",
              (long)((uint8_t *)slot - (uint8_t *)hp), sv, *slot, (unsigned long long)avant_g_stats.collections);
      vp_describe("holder", hp);
      vp_describe("referent", sv);
      gc_die("avant gc verify: proof: an old object changed without its log");
    }
  });
}

/* The holders that named the unreachable old object X at the last full
 * collection, by the copy (at most eight). */
static void *vp_lost;
static int vp_lost_n;

static void vp_holder_of_lost(AvantHeader *h, Block *b) {
  void *hp = payload_of(h);
  (void)b;
  if (!vp_bit(vp_old, h) || h->type_id == AVANT_TYPE_BYTES || vp_lost_n >= 8) {
    return;
  }
  EACH_REF_SLOT(hp, slot, {
    if (vp_shadow_word(slot) == vp_lost && vp_lost_n < 8) {
      vp_lost_n++;
      fprintf(stderr, "avant gc verify: proof:   held then by word +%ld (now %p) of a holder that is %s, %s\n",
              (long)((uint8_t *)slot - (uint8_t *)hp), *slot,
              (h->flags & AVANT_FLAG_LOGGED) ? "logged" : "not logged",
              vb_test(vb_seen, hp, AVANT_FLAG_VSEEN) ? "reachable" : "unreachable");
      vp_describe("holder", hp);
    }
  });
}

static void vp_reach(AvantHeader *h, Block *b) {
  void *p = payload_of(h);
  (void)b;
  if (!(h->flags & AVANT_FLAG_HEAP) || (h->flags & AVANT_FLAG_YOUNG)) {
    return;
  }
  if (!vp_grown && !vp_bit(vp_all, h)) {
    fprintf(stderr, "avant gc verify: proof: the proof holds and an object that is not young was not in the heap at "
                    "the last full collection, before coll=%llu\n",
            (unsigned long long)avant_g_stats.collections);
    vp_describe("object", p);
    gc_die("avant gc verify: proof: an object became old unnoticed");
  }
  if (vp_bit(vp_old, h) && !vb_test(vb_seen, p, AVANT_FLAG_VSEEN)) {
    LargeIter it;
    AvantHeader *lh;
    fprintf(stderr, "avant gc verify: proof: the proof holds and an old object is unreachable, before coll=%llu\n",
            (unsigned long long)avant_g_stats.collections);
    vp_describe("referent", p);
    vp_lost = p;
    vp_lost_n = 0;
    EACH_MATURE_BLOCK(mb, { gc_foreach_block_object(mb, vp_holder_of_lost); });
    gc_large_iter_init(&it);
    while ((lh = gc_large_next(&it))) {
      vp_holder_of_lost(lh, NULL);
    }
    if (!vp_lost_n) {
      fprintf(stderr, "avant gc verify: proof:   no old object held it then: a root did\n");
    }
    gc_die("avant gc verify: proof: the old heap changed and the proof held");
  }
}

static void vp_each_object(void (*fn)(AvantHeader *, Block *)) {
  LargeIter it;
  AvantHeader *lh;
  EACH_MATURE_BLOCK(mb, { gc_foreach_block_object(mb, fn); });
  gc_large_iter_init(&it);
  while ((lh = gc_large_next(&it))) {
    fn(lh, NULL);
  }
}

/* The barrier's slow call is logging the holder HP (gc_proof_log, before
 * it reads a word): an old holder must still hold every reference the
 * copy holds, or a store came before this barrier. Checked here, where
 * the late barrier's caller is on the stack: the report gives the return
 * addresses (addr2line on the program resolves them), which the checks at
 * the next collection cannot. */
void gc_verify_proof_logging(void *hp) {
  const AvantHeader *h = avant_header(hp);
  if (!vp_words || !vp_bit(vp_old, h) || h->type_id == AVANT_TYPE_BYTES) {
    return;
  }
  EACH_REF_SLOT(hp, slot, {
    void *sv = vp_shadow_word(slot);
    if (vp_heap_ref(sv) && *slot != sv) {
      void *bt[24];
      int n;
      fprintf(stderr,
              "avant gc verify: proof: a store came before its barrier: word +%ld held %p at the last full "
              "collection and holds %p when the holder is logged, after coll=%llu\n",
              (long)((uint8_t *)slot - (uint8_t *)hp), sv, *slot, (unsigned long long)avant_g_stats.collections);
      vp_describe("holder", hp);
      vp_describe("referent", sv);
      n = backtrace(bt, 24);
      backtrace_symbols_fd(bt, n, 2);
      gc_die("avant gc verify: proof: a reference was overwritten before the barrier that logs its holder");
    }
  });
}

/* At a collection's start (FULL: a full one, or the program's exit),
 * with HOLDS the proof's verdict there (gc_proof_check): 1, it holds; 2,
 * it holds for the old objects and objects became old since the last
 * full collection (the sticky full collection); 0, it does not. */
void gc_verify_proof(int full, int holds) {
  const GcProof *p = &gc_heap.proof;
  vp_grown = holds == 2;
  if (p->broken >= PROOF_THREADS) {
    return;
  }
  if (vp_words) {
    uint32_t j = vp_log_seen;
    while (vp_holders_seen < p->holders_n) {
      vp_holder(p->holders[vp_holders_seen++], &j);
    }
    vp_log_seen = j;
    if (full || holds) {
      vp_each_object(vp_unlogged);
    }
  }
  if (holds) {
    vb_ensure();
    verify_each_root(verify_tls_slot, 0);
    while (gc_heap.work_n) {
      void *o = verify_pop();
      EACH_REF_SLOT_WALK(o, slot, { verify_trace(*slot); });
    }
    vp_each_object(vp_reach);
    verify_clear_traced();
  }
}

/* Between two full collections a side mark is an old object's and
 * nothing else's while the sticky full collection may run (the last full
 * collection saved its line marks and did not leave the young generation
 * young): the sticky mark stops at a marked object as at an old one, and
 * the log takes a marked holder for an old one (avant_gc_proof.c). Asked
 * before every collection, while the eager start bits stand in for the
 * real ones (gc_verify_starts_begin): every mark of a block of small
 * objects lies in a block in use, at an object's start, on an object that
 * is not young. A mark left where an object was before its block was
 * freed (the defragmenter's evacuated blocks, gc_defrag_release) fails
 * here, in the block out of use or on what the block holds next, before
 * the sticky mark could pass over that object and free its lines under
 * it. The large objects' marks are the large sweep's and are not asked. */
void gc_verify_marks_old(void) {
  uint64_t n = gc_heap.committed >> CHUNK_SHIFT;
  uint64_t c;
  /* The headers are read only on the pages written since the last
   * verification, when that one checked every mark: a header is young only
   * if a write to its page made it so (an allocation over a freed line, an
   * aged copy), and every other header was read there and found old. The
   * block's state and its start bits, outside the heap, are read for every
   * mark. */
  const int clean_ok = vmo_valid && vmo_sd_fresh;
  if (!gc_heap.proof.lines_saved || gc_heap.proof.no_sticky) {
    vmo_valid = 0;
    return;
  }
  for (c = 0; c < n; c++) {
    uint64_t k;
    if (gc_heap.chunks[c].kind != CHUNK_SMALL) {
      continue;
    }
    for (k = c * BLOCKS_PER_CHUNK; k < (c + 1) * BLOCKS_PER_CHUNK; k++) {
      const Block *b = &gc_heap.blocks[k];
      const uint64_t *m = &gc_heap.marks[k * START_WORDS];
      const size_t p0 = (size_t)(b->base - gc_heap.base) / PAGE_SIZE;
      int w;
      for (w = 0; w < START_WORDS; w++) {
        uint64_t bits = m[w];
        if (!bits) {
          continue;
        }
        if (b->in_use && !(bits & ~b->start[w]) && clean_ok) {
          /* Every mark of the word is at an object's start: its headers
           * are read only if their page was written. */
          size_t pi = p0 + ((size_t)w * 64 * 8) / PAGE_SIZE;
          if (pi < sd_map_cap && !(sd_map[pi] & SD_BIT)) {
            vmo_clean += (uint64_t)__builtin_popcountll(bits);
            continue;
          }
        }
        while (bits) {
          int bit = __builtin_ctzll(bits);
          const uint8_t *at = b->base + ((size_t)w * 64 + (size_t)bit) * 8;
          const char *what = NULL;
          bits &= bits - 1;
          /* A block out of use is not read (it may be held PROT_NONE). */
          if (!b->in_use) {
            what = "in a block out of use";
          } else if (!((b->start[w] >> bit) & 1ULL)) {
            what = "where no object starts";
          } else if (((const AvantHeader *)at)->flags & (AVANT_FLAG_YOUNG | AVANT_FLAG_SURVIVED)) {
            what = "on a young object";
          }
          if (what) {
            fprintf(stderr, "avant gc verify: sticky: a side mark %s at %p (block %p), before coll=%llu\n", what,
                    (const void *)at, (const void *)b->base, (unsigned long long)avant_g_stats.collections + 1);
            gc_die("avant gc verify: sticky: a side mark that is not an old object's");
          }
        }
      }
    }
  }
  vmo_valid = 1;
}

/* The sticky full collection's mark is done (gc_collect, after the late
 * start bits): it must have marked exactly what a trace would. The
 * verifier traces from the roots alone; every object it reaches must be
 * marked (an old object by the last full collection, any other by this
 * mark: "missed a reachable object"), and every marked object it does
 * not reach must not exist ("kept an unreachable object": the proof held
 * for the old objects, and the mark starts only from reachable ones). */
static void vs_unreached(AvantHeader *h, Block *b) {
  void *p = payload_of(h);
  if (!(h->flags & AVANT_FLAG_HEAP) || (h->flags & AVANT_FLAG_YOUNG) || !full_marked(h)) {
    return;
  }
  if (!vb_test(vb_seen, p, AVANT_FLAG_VSEEN)) {
    fprintf(stderr, "avant gc verify: sticky: a marked object is unreachable, coll=%llu\n",
            (unsigned long long)avant_g_stats.collections);
    vp_describe("object", p);
    gc_die("avant gc verify: sticky: the sticky full collection kept an unreachable object");
  }
  /* Its lines are live (an old object's from the line marks put back, any
   * other's from this mark), or the sweep would free them under it. */
  if (b) {
    size_t off = (size_t)((uint8_t *)h - b->base);
    size_t total = align_up(sizeof(AvantHeader) + (size_t)h->size);
    size_t l;
    for (l = off >> LINE_SHIFT; l <= (off + total - 1) >> LINE_SHIFT; l++) {
      if (b->line_mark[l] != gc_heap.line_epoch) {
        fprintf(stderr, "avant gc verify: sticky: a marked object's line %zu is not live, coll=%llu\n", l,
                (unsigned long long)avant_g_stats.collections);
        vp_describe("object", p);
        gc_die("avant gc verify: sticky: the sticky full collection would free a live object's line");
      }
    }
  }
}

void gc_verify_sticky_mark(void) {
  size_t i;
  vb_ensure();
  verify_each_root(verify_tls_slot, 0);
  while (gc_heap.work_n) {
    void *o = verify_pop();
    EACH_REF_SLOT_WALK(o, slot, { verify_trace(*slot); });
  }
  for (i = 0; i < gc_heap.vnoted_n; i++) {
    void *o = gc_heap.vnoted[i];
    if (!full_marked(avant_header(o))) {
      fprintf(stderr, "avant gc verify: sticky: a reachable object is not marked, coll=%llu\n",
              (unsigned long long)avant_g_stats.collections);
      vp_describe("object", o);
      gc_die("avant gc verify: sticky: the sticky full collection missed a reachable object");
    }
  }
  vp_each_object(vs_unreached);
  verify_clear_traced();
}

/* Generated code links a record that is not a first-frame function's
 * inline with no test (avant_rt.h; the compiler's emit_gc.av): it relies
 * on the thread having a record already. Asked before every collection:
 * each registered thread's outermost record, when it holds its root words
 * in place (generated code's), is the one avant_gc_frame_enter linked
 * when the thread had none (a first-frame function's), and each in-place
 * record's desc maps words inside a sane bound. A record linked inline on
 * a thread with no frame would be the bottom of its chain without
 * registering the thread or running the foreign thread's return to
 * running; it fails here. */
void gc_verify_frames(void) {
  ThreadReg *t;
  for (t = gc_heap.threads; t; t = t->next) {
    const Frame *last = NULL;
    uint32_t depth = 0;
    EACH_FRAME(gc_thread_frames(t), f, {
      uintptr_t d = gc_frame_desc(f);
      if ((d & AVANT_GC_FRAME_INPLACE) == 0 && (d & AVANT_GC_FRAME_MAPPED) != 0) {
        const AvantGcFrameMap *m = (const AvantGcFrameMap *)(d - AVANT_GC_FRAME_MAPPED);
        if (m->n == 0 || m->n > 1u << 20) {
          fprintf(stderr, "avant gc verify: frames: thread %d's record %p maps %llu root words, before coll=%llu\n",
                  t->tid, (const void *)f, (unsigned long long)m->n,
                  (unsigned long long)avant_g_stats.collections + 1);
          gc_die("avant gc verify: frames: an in-place record's map is not one");
        }
      }
      last = f;
      depth++;
    });
    if (last && gc_frame_inplace(last) && (!t->owner || t->owner->base_frame != last)) {
      fprintf(stderr,
              "avant gc verify: frames: thread %d's outermost record %p (%u records) was linked inline, not by "
              "avant_gc_frame_enter, before coll=%llu\n",
              t->tid, (const void *)last, depth, (unsigned long long)avant_g_stats.collections + 1);
      gc_die("avant gc verify: frames: a generated record linked inline with no frame below it");
    }
  }
}
