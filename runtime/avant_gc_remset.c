#define _GNU_SOURCE
#define _DEFAULT_SOURCE

#include "avant_gc_internal.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The remembered set and the store barriers (moved from
 * avant_rt.c): mature objects that may name young ones, the set's upkeep
 * after young and full collections, and the barrier entry points
 * avant_barrier and avant_barrier_at. (E's frontier policy, which kept a
 * remembered entry across young collections while its last scan found a
 * young field, went with E: S+
 * empties the set at every young collection and remembers again only the
 * holders of objects that stay young, gc_rem_keep_young_holders.) */

/* A mutator's change of header flag bits: in a shared
 * program an atomic or (and), since threads remember, card and pin the
 * same object without a common lock (a plain read-modify-write could
 * drop another thread's bit); a plain one with one mutator, and in a
 * collection (every other thread is stopped). */
void gc_hdr_or(AvantHeader *h, uint16_t bits) {
  if (rem_locked() && !gc_thread.collecting) {
    __atomic_fetch_or(&h->flags, bits, __ATOMIC_RELAXED);
  } else {
    h->flags |= bits;
  }
}

void gc_hdr_and(AvantHeader *h, uint16_t bits) {
  if (rem_locked() && !gc_thread.collecting) {
    __atomic_fetch_and(&h->flags, bits, __ATOMIC_RELAXED);
  } else {
    h->flags &= bits;
  }
}

static void rem_push(void ***v, uint32_t *n, uint32_t *cap, void *obj) {
  if (*n == *cap) {
    *cap = *cap ? *cap * 2 : 64;
    *v = gc_xrealloc(*v, *cap * sizeof(void *));
  }
  (*v)[(*n)++] = obj;
}

/* OBJ joins the set with BIT (REM, or REMC for a carded object). In a
 * shared program, outside a collection (MMTk's modbuf):
 * the thread sets the bit by an atomic or, and the one thread that set
 * it appends OBJ to its own buffer, merged into the set at the next
 * collection's pause (gc_rem_merge_all), so no barrier takes a lock and
 * no object is in the set twice. (Every such add used to take
 * rem_mu.) */
static void rem_add_bit(void *obj, uint16_t bit) {
  AvantHeader *h = avant_header(obj);
  if (rem_locked() && !gc_thread.collecting) {
    uint16_t old;
    if (avant_hdr_flags(h) & bit) {
      return;
    }
    old = __atomic_fetch_or(&h->flags, bit, __ATOMIC_RELAXED);
    if (old & bit) {
      return;
    }
    rem_push(&gc_thread.rembuf, &gc_thread.rembuf_n, &gc_thread.rembuf_cap, obj);
    gc_thread.rem_adds++;
    return;
  }
  if (h->flags & bit) {
    return;
  }
  h->flags |= bit;
  rem_push(&gc_heap.remset, &gc_heap.rem_n, &gc_heap.rem_cap, obj);
  gc_heap.ctr.rem.adds++;
}

/* G's buffer joins the set (a collection, or G's own thread under the
 * world lock as it unregisters). */
static void rem_merge(GcThread *g) {
  uint32_t i;
  for (i = 0; i < g->rembuf_n; i++) {
    rem_push(&gc_heap.remset, &gc_heap.rem_n, &gc_heap.rem_cap, g->rembuf[i]);
  }
  g->rembuf_n = 0;
  gc_heap.ctr.rem.adds += g->rem_adds;
  g->rem_adds = 0;
}

/* At the start of every collection, after the handshake: every
 * registered thread's buffer and the collector's own join the set, in
 * the order of the thread list. Every other thread is stopped or native
 * (a native thread runs no barrier). */
void gc_rem_merge_all(void) {
  ThreadReg *t;
  for (t = gc_heap.threads; t; t = t->next) {
    if (t->owner && t->owner != &gc_thread) {
      rem_merge(t->owner);
    }
  }
  rem_merge(&gc_thread);
}

/* An unregistering thread's buffer joins the set (under the world lock,
 * which a collection holds while it reads the set). */
void gc_rem_thread_leave(void) {
  rem_merge(&gc_thread);
}

/* gc_carded for the barriers: the type table is read out of line, for
 * a large object that is not a pointer buffer only, so that
 * avant_barrier's common path (a small record) keeps no register for it
 * (in line it cost every call of avant_barrier two more saved registers:
 * LangArena's compress_lzwdecode-pure counted 38 M more instructions
 * there). */
static __attribute__((noinline)) int type_carded(uint32_t id) {
  return (gc_heap.refs[id] & TYPE_REFS_CARD) != 0;
}

/* FL is H's flags as the caller read them (avant_hdr_flags): LARGE and
 * the type never change while the object lives. */
static inline int barrier_carded(uint16_t fl, const AvantHeader *h) {
  return (fl & AVANT_FLAG_LARGE) && (h->type_id == AVANT_TYPE_PTRS || type_carded(h->type_id));
}

static void rem_add(void *obj) {
  AvantHeader *h = avant_header(obj);
  uint16_t fl = avant_hdr_flags(h);
  if (__builtin_expect((fl & AVANT_FLAG_LARGE) != 0, 0) && barrier_carded(fl, h)) {
    rem_add_bit(obj, AVANT_FLAG_REMC);
    return;
  }
  rem_add_bit(obj, AVANT_FLAG_REM);
}

void gc_keep_add(void *obj) {
  if (gc_heap.keep_n == gc_heap.keep_cap) {
    gc_heap.keep_cap = gc_heap.keep_cap ? gc_heap.keep_cap * 2 : 64;
    gc_heap.keep = gc_xrealloc(gc_heap.keep, gc_heap.keep_cap * sizeof(void *));
  }
  gc_heap.keep[gc_heap.keep_n++] = obj;
}

/* Does a field's word P name a young object (one with YOUNG)? By the
 * field rule (avant_gc_internal.h) the range
 * test alone says whether P names a heap object, and then P is its
 * start (it used to be gc_object_payload's lookup of every field). */
static inline int slot_names_young(void *p) {
  Block *b;
  AvantHeader *ol;
  void *start = gc_field_object(p, &b, &ol);
  return start && gc_young_at(start, b, ol);
}

static int rem_names_young(void *obj) {
  int found = 0;
  if (avant_header(obj)->type_id == AVANT_TYPE_BYTES) {
    return 0;
  }
  EACH_REF_SLOT(obj, slot, {
    if (!found) {
      found = slot_names_young(*slot);
    }
  });
  return found;
}

/* Candidate S: after an S young collection emptied
 * the remembered set, the holders on the keep list (the trace's holders
 * of a young large object, and the young large objects promoted at this
 * collection, promote_young_large) are remembered when they are not young
 * and a field still names a young object: a young large object survives
 * its first young collection young. The keep list is emptied. */
void gc_rem_keep_young_holders(void) {
  uint32_t i;
  for (i = 0; i < gc_heap.keep_n; i++) {
    void *obj = gc_heap.keep[i];
    /* A carded holder is remembered by its cards (gc_cards_settle). */
    if (!gc_is_heap_payload(obj, NULL, NULL) || (avant_header(obj)->flags & AVANT_FLAG_YOUNG) ||
        (avant_header(obj)->flags & AVANT_FLAG_REM) || gc_carded(avant_header(obj))) {
      continue;
    }
    if (rem_names_young(obj)) {
      rem_add(obj);
    }
  }
  gc_side_use(GC_SIDE_KEEP, (uint64_t)gc_heap.keep_n * sizeof(void *));
  gc_heap.keep_n = 0;
}

/* A full collection that left young buffers young (FULL_KEEP_LARGE):
 * each holder its mark met naming one (the keep list from
 * keep_large_k0) joins the remembered set, a carded one with every card
 * counted as marked until the next young collection settles them. The
 * holders are marked (the mark met them by scanning them), so the scrub
 * keeps each while it names a young object. */
void gc_rem_keep_large_holders(void) {
  uint32_t i;
  for (i = gc_heap.keep_large_k0; i < gc_heap.keep_n; i++) {
    void *obj = gc_heap.keep[i];
    AvantHeader *h = avant_header(obj);
    if (h->flags & (AVANT_FLAG_YOUNG | AVANT_FLAG_REM | AVANT_FLAG_REMC)) {
      continue;
    }
    if (gc_carded(h)) {
      h->flags |= AVANT_FLAG_CARD_ALL;
      rem_add_bit(obj, AVANT_FLAG_REMC);
    } else {
      rem_add_bit(obj, AVANT_FLAG_REM);
    }
  }
  gc_heap.keep_n = gc_heap.keep_large_k0;
}

/* After a young collection: the cards of every carded
 * object it reached (the carded list: the carded buffers among
 * the noted objects, in the same order; this used to read every noted
 * entry's header to find them) are made
 * exact, and the object is
 * remembered (REMC) when a card is still marked. One scanned only by its
 * marked cards (CARD_SCAN) has those cards rechecked: a card stays marked
 * when one of its slots names an object still young (an aged copy, a
 * young large object; gc_young_at), else it is cleared. One scanned
 * whole (CARD_ALL, a root or a young object named it, or it was promoted
 * now) has every card cleared and then each slot naming a young object
 * marks its card. Run after the young large objects' fate and the set's
 * emptying (rem_empty), before the noted list is cleared. A young object
 * needs no card (it is traced whole while young). */
void gc_cards_settle(void) {
  uint32_t i;
  for (i = 0; i < gc_heap.carded_n; i++) {
    void *p = gc_heap.carded[i];
    AvantHeader *h = avant_header(p);
    int any = 0;
    if ((h->flags & (AVANT_FLAG_FORWARDED | AVANT_FLAG_YOUNG)) || !gc_carded(h)) {
      continue;
    }
    if (h->flags & AVANT_FLAG_CARD_SCAN) {
      /* Each marked card is cleared before its slots are read (one with
       * no reference slot, which an element's span may mark, stays
       * clear). */
      EACH_CARD_SLOT_AT(p, slot, { gc_heap.cards[ecs_c_] = 0; }, {
        if (!gc_heap.cards[ecs_c_] && slot_names_young(*slot)) {
          gc_heap.cards[ecs_c_] = 1;
          any = 1;
        }
      });
    } else {
      gc_cards_clear(p);
      EACH_REF_SLOT(p, slot, {
        if (slot_names_young(*slot)) {
          gc_heap.cards[gc_card_index(slot)] = 1;
          any = 1;
        }
      });
    }
    h->flags &= (uint16_t)~AVANT_FLAG_CARD_ALL;
    if (any) {
      rem_add_bit(p, AVANT_FLAG_REMC);
    }
  }
}

/* The remembered set after
 * a full collection's mark (and its defragmentation, which rewrote the
 * entries it moved), before the sweep, O(set). An entry whose holder is
 * unmarked is dead and dropped: before, it stayed, and a later young
 * collection scanned the dead object's stale fields as roots, or, once
 * its address held a new object, scanned that unrelated object (start
 * bits cannot tell). An entry whose header lacks REM
 * is such an address (a new object the barrier never remembered) or a
 * duplicate left by one, and is dropped too. A live holder that names
 * no young object leaves the set with REM cleared (the barrier re-adds
 * it at its next store); with the nursery off (AVANT_NURSERY=0) no young
 * collection reads the set, so every entry leaves it, and avant_barrier
 * remembers nothing. Kept entries are made unique with the header's
 * MARKED, which no full collection uses, cleared before return. */
void gc_rem_full_scrub(void) {
  uint32_t i;
  uint32_t w = 0;
  for (i = 0; i < gc_heap.rem_n; i++) {
    void *obj = gc_heap.remset[i];
    AvantHeader *h;
    if (!gc_is_heap_payload(obj, NULL, NULL)) {
      continue;
    }
    h = avant_header(obj);
    if ((h->flags & (AVANT_FLAG_REM | AVANT_FLAG_REMC)) == 0 || (h->flags & AVANT_FLAG_MARKED)) {
      continue;
    }
    /* A carded entry (REMC) is kept whole: its cards say nothing about
     * what defragmentation moved, so the next young collection scans it
     * whole and marks its cards again (CARD_ALL; gc_cards_settle). */
    if (!full_marked(h) || gc_heap.set.nursery_off || !rem_names_young(obj)) {
      h->flags &= (uint16_t)~(AVANT_FLAG_REM | AVANT_FLAG_REMC | AVANT_FLAG_CARD_ALL);
      continue;
    }
    if (h->flags & AVANT_FLAG_REMC) {
      h->flags |= AVANT_FLAG_CARD_ALL;
    }
    h->flags |= AVANT_FLAG_MARKED;
    gc_heap.remset[w] = obj;
    w++;
  }
  gc_heap.rem_n = w;
  for (i = 0; i < gc_heap.rem_n; i++) {
    avant_header(gc_heap.remset[i])->flags &= (uint16_t)~AVANT_FLAG_MARKED;
  }
}

void avant_barrier(void *obj) {
  AvantHeader *h;
  /* With the nursery off no young collection runs, so nothing is
   * remembered (the set grew without bound: churn.av kept 1.6 M
   * entries). */
  if (!obj || gc_thread.collecting || gc_heap.set.nursery_off) {
    return;
  }
  /* The compiler passes the object being stored into. A nursery object
   * is scanned from the roots, so the hot path is the flag in the header
   * and not a block-table lookup. */
  if (((uintptr_t)obj & (ALIGN - 1)) == 0) {
    uint16_t fl;
    h = avant_header(obj);
    fl = avant_hdr_flags(h);
    if (fl & AVANT_FLAG_HEAP) {
      /* Already scanned from the roots. */
      if (fl & AVANT_FLAG_YOUNG) {
        return;
      }
      /* Already in the remembered set. (The proof's log is not asked: an
       * old object in the set was logged when the call below remembered
       * it, or it names a young object a collection left young, and the
       * store that put that reference there was logged.) */
      if (fl & AVANT_FLAG_REM) {
        return;
      }
      /* A carded object named without its slot: every
       * card counts as marked until the next young collection. */
      if (barrier_carded(fl, h) && gc_is_heap_payload(obj, NULL, NULL)) {
        /* Read again after the lookup (fl would be kept in a register
         * saved across the call, on every path of the function). */
        if (!(avant_hdr_flags(h) & AVANT_FLAG_REMC)) {
          gc_proof_store(obj, h);
        }
        rem_add_bit(obj, AVANT_FLAG_REMC);
        gc_hdr_or(h, AVANT_FLAG_CARD_ALL);
        return;
      }
    }
  }
  if (!gc_is_heap_payload(obj, NULL, NULL)) {
    return;
  }
  /* An old object's first store since the last full collection: the
   * references it holds are logged before the store (avant_gc_proof.c). */
  gc_proof_store(obj, avant_header(obj));
  rem_add(obj);
}

/* The carded object's part of the slot barrier, after its cards: it
 * joins the set (REMC) at its first store since a collection emptied
 * the set. The proof's log is asked here, where the set is (a carded
 * buffer is above the size the log takes, so this breaks the proof:
 * PROOF_BIG, avant_gc_proof.c), and a store into a buffer already in the
 * set pays nothing for it. */
static inline __attribute__((always_inline)) void barrier_carded_rem(void *obj, AvantHeader *h) {
  if (!(avant_hdr_flags(h) & AVANT_FLAG_REMC)) {
    gc_proof_store(obj, h);
    rem_add_bit(obj, AVANT_FLAG_REMC);
  }
}

/* The slot barrier of a mature large object that is not a pointer
 * buffer: an element buffer with a reference word (carded) has every
 * card from SLOT to one element's size after it marked, clipped at the
 * object's end; any other object takes avant_barrier. A function of its
 * own, so that the pointer buffer's path in avant_barrier_slot keeps the
 * instructions it had (with the table read and the span in line the
 * compiler gave the whole function a frame and more register moves:
 * LangArena's etc_cachesimulation-common, whose Hash(String, CNode)
 * stores take the pointer buffer's path, counted 1.7% more
 * instructions). */
static __attribute__((noinline)) void barrier_slot_span(void *obj, void *slot) {
  AvantHeader *h = avant_header(obj);
  uint64_t desc = gc_heap.refs[h->type_id];
  uint8_t *end = (uint8_t *)obj + h->size;
  if (!(desc & TYPE_REFS_CARD)) {
    avant_barrier(obj);
    return;
  }
  int in_span = (uint8_t *)slot >= (uint8_t *)obj && (uint8_t *)slot < end;
  if (in_span) {
    uint8_t *last = (uint8_t *)slot + (size_t)(desc >> TYPE_REFS_SPAN_SHIFT) - 1;
    uint64_t c = gc_card_index(slot);
    uint64_t ce;
    if (last >= end) {
      last = end - 1;
    }
    ce = gc_card_index(last);
    gc_card_mark(c);
    while (c < ce) {
      gc_card_mark(++c);
    }
  }
  barrier_carded_rem(obj, h);
  if (!in_span) {
    gc_hdr_or(h, AVANT_FLAG_CARD_ALL);
  }
}

/* The barrier with the slot (card marking): a
 * store of a reference into SLOT of OBJ. For a mature carded object (a
 * large pointer buffer, or a large element buffer of structs or unions
 * with a reference word) every card from SLOT up to one element's size
 * after it (clipped at the object's end) is marked and the object is in
 * the set (REMC): a store of a whole element passes the element's start,
 * and its reference words may lie in the next card; a store of one field
 * passes the field's address, which lies in that span too. No division:
 * the span is the type's (TYPE_REFS_CARD). A slot outside the object
 * counts as every card. For any other object it is avant_barrier(OBJ).
 * Generated code calls it for an element store whose holder the inline
 * test did not skip; runtime C calls it where it knows the slot. Never
 * collects. */
void avant_barrier_slot(void *obj, void *slot) {
  AvantHeader *h;
  if (!obj || gc_thread.collecting || gc_heap.set.nursery_off) {
    return;
  }
  /* A large object's header is at a fixed place in its run, and the
   * range compare keeps the card index inside the table (no start-bit
   * lookup on this per-store path). */
  if (((uintptr_t)obj & (ALIGN - 1)) == 0 &&
      (uint64_t)((uintptr_t)obj - (uintptr_t)gc_heap.base) < gc_committed()) {
    h = avant_header(obj);
    if ((avant_hdr_flags(h) & (AVANT_FLAG_HEAP | AVANT_FLAG_YOUNG | AVANT_FLAG_LARGE)) ==
        (AVANT_FLAG_HEAP | AVANT_FLAG_LARGE)) {
      uint16_t f2 = avant_hdr_flags(h);
      if ((f2 & (AVANT_FLAG_REMC | AVANT_FLAG_CARD_ALL)) == (AVANT_FLAG_REMC | AVANT_FLAG_CARD_ALL)) {
        return;
      }
      /* A pointer buffer's slot is one word, in one card. */
      if (h->type_id == AVANT_TYPE_PTRS) {
        int in_span = (uint8_t *)slot >= (uint8_t *)obj && (uint8_t *)slot < (uint8_t *)obj + h->size;
        if (in_span) {
          gc_card_mark(gc_card_index(slot));
        }
        barrier_carded_rem(obj, h);
        if (!in_span) {
          gc_hdr_or(h, AVANT_FLAG_CARD_ALL);
        }
        return;
      }
      barrier_slot_span(obj, slot);
      return;
    }
  }
  avant_barrier(obj);
}

void avant_gc_moved(void *obj) {
  AvantHeader *h;
  if (!obj || gc_thread.collecting || ((uintptr_t)obj & (ALIGN - 1)) != 0 ||
      (uint64_t)((uintptr_t)obj - (uintptr_t)gc_heap.base) >= gc_committed()) {
    return;
  }
  h = avant_header(obj);
  if ((avant_hdr_flags(h) & (AVANT_FLAG_HEAP | AVANT_FLAG_YOUNG | AVANT_FLAG_REMC | AVANT_FLAG_CARD_ALL)) ==
          (AVANT_FLAG_HEAP | AVANT_FLAG_REMC) &&
      gc_carded(h)) {
    gc_hdr_or(h, AVANT_FLAG_CARD_ALL);
  }
}

/* The barrier for a store through an address that may be
 * inside a heap object (a struct method's self, a struct field reached
 * through such a self): remembers the object containing addr, like
 * avant_barrier(object). An address on this thread's stack, or outside
 * the heap, is a no-op. Never collects. */
void avant_barrier_at(void *addr) {
  Block *b = NULL;
  void *start;
  if (!addr || gc_thread.collecting) {
    return;
  }
  if (gc_thread.reg.stack_lo && (uint8_t *)addr >= (uint8_t *)gc_thread.reg.stack_lo &&
      (uint8_t *)addr < (uint8_t *)gc_thread.reg.stack_hi) {
    return;
  }
  start = gc_object_payload(addr, &b, NULL);
  if (!start) {
    return;
  }
  avant_barrier(start);
}
