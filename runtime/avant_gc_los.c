#define _GNU_SOURCE
#define _DEFAULT_SOURCE

#include "avant_gc_internal.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The large-object space (in the heap's chunks). An object too large for a
 * block (or a medium scalar buffer) takes an exact run of whole 4 KiB pages,
 * ceil((16 + size) / 4096), first fit from the free-page bitmap of a
 * large-object chunk (CHUNK_LARGE); an object larger than a chunk holds
 * takes a run of whole contiguous chunks (CHUNK_HUGE, then
 * CHUNK_HUGE_CONT). Its header is 8 bytes into the run's first page (the
 * payload is 16-aligned) and has its start bit; the page table (gc_heap.pages)
 * names every page's run, so an interior address is one table read
 * (avant_gc_heap.c). Large objects never move. No list, hash or address
 * range: every walk goes over the chunks (gc_large_next), and the bytes
 * the large objects hold are a counter (gc_heap.large_bytes). Every large
 * object is born young and dies young: gc_reclaim_young_large. */

static uint64_t run_pages(size_t payload) {
  return ((uint64_t)payload + 16 + PAGE_SIZE - 1) >> PAGE_SHIFT;
}

/* The bytes of H's page run: what the object charges to the heap. */
size_t gc_large_bytes(const AvantHeader *h) {
  return (size_t)(run_pages((size_t)h->size) << PAGE_SHIFT);
}

static uint64_t chunk_index(const void *p) {
  return (uint64_t)((uintptr_t)p - (uintptr_t)gc_heap.base) >> CHUNK_SHIFT;
}

static void bits_set(uint64_t *a, uint32_t from, uint32_t n, int on) {
  uint32_t i;
  for (i = from; i < from + n;) {
    if ((i & 63) == 0 && i + 64 <= from + n) {
      a[i >> 6] = on ? ~0ULL : 0;
      i += 64;
      continue;
    }
    if (on) {
      a[i >> 6] |= 1ULL << (i & 63);
    } else {
      a[i >> 6] &= ~(1ULL << (i & 63));
    }
    i++;
  }
}

/* The first run of N free pages in A (a set bit is an allocated page),
 * or -1. */
static int first_fit(const uint64_t *a, uint32_t n);

/* The first run of N free pages of a chunk that are all resident
 * (LARGE_RESIDENT_FIT): first fit over the pages that are allocated or
 * clean taken as used. */
static int resident_fit(const uint64_t *a, const uint64_t *d, uint32_t n) {
  uint64_t m[PAGE_WORDS];
  uint32_t i;
  for (i = 0; i < PAGE_WORDS; i++) {
    m[i] = a[i] | ~d[i];
  }
  return first_fit(m, n);
}

static int first_fit(const uint64_t *a, uint32_t n) {
  uint32_t p = 0;
  uint32_t run = 0;
  uint32_t start = 0;
  while (p < PAGES_PER_CHUNK) {
    uint64_t w = a[p >> 6];
    if ((p & 63) == 0 && w == ~0ULL) {
      run = 0;
      p += 64;
      continue;
    }
    if ((p & 63) == 0 && w == 0) {
      if (run == 0) {
        start = p;
      }
      run += 64;
      if (run >= n) {
        return (int)start;
      }
      p += 64;
      continue;
    }
    if ((w >> (p & 63)) & 1ULL) {
      run = 0;
    } else {
      if (run == 0) {
        start = p;
      }
      run++;
      if (run >= n) {
        return (int)start;
      }
    }
    p++;
  }
  return -1;
}

/* A chunk made a large-object chunk: no page allocated, its start bits
 * and page table clear; a reused chunk's pages are all dirty. */
static uint64_t make_large_chunk(void) {
  uint64_t c = gc_chunk_take(1);
  GcChunk *ch = &gc_heap.chunks[c];
  int dirty = ch->dirty;
  memset(&gc_heap.starts[c * CHUNK_START_WORDS], 0, CHUNK_START_WORDS * sizeof(uint64_t));
  memset(&gc_heap.pages[c * PAGES_PER_CHUNK], 0, PAGES_PER_CHUNK * sizeof(uint32_t));
  memset(ch, 0, sizeof(GcChunk));
  ch->kind = CHUNK_LARGE;
  if (dirty) {
    memset(ch->dirty_pages, 0xff, sizeof(ch->dirty_pages));
  }
  if (gc_heap.lchunks_n == gc_heap.lchunks_cap) {
    gc_heap.lchunks_cap = gc_heap.lchunks_cap ? gc_heap.lchunks_cap * 2 : 16;
    gc_heap.lchunks = gc_xrealloc(gc_heap.lchunks, gc_heap.lchunks_cap * sizeof(uint32_t));
  }
  gc_heap.lchunks[gc_heap.lchunks_n++] = (uint32_t)c;
  /* Its dirty pages are resident and free; a clean one is empty with
   * nothing resident (gc_heap_return's counts). */
  gc_chunk_account(c, 1);
  return c;
}

/* Take a run for PAYLOAD bytes; returns the header (8 bytes into the
 * run), the payload zeroed (left as its pages were for the thread's
 * unzeroed Bytes, gc_thread.los_nozero), the start bit not yet set. */
static AvantHeader *take_run(size_t payload, int nozero) {
  uint64_t n = run_pages(payload);
  if (n <= PAGES_PER_CHUNK) {
    uint32_t i;
    uint64_t c = 0;
    int p = -1;
    GcChunk *ch;
    uint8_t *run;
    uint32_t k;
    for (i = 0; TUNE(resident_fit, LARGE_RESIDENT_FIT) && i < gc_heap.lchunks_n; i++) {
      ch = &gc_heap.chunks[gc_heap.lchunks[i]];
      if (PAGES_PER_CHUNK - ch->used >= n) {
        p = resident_fit(ch->alloc, ch->dirty_pages, (uint32_t)n);
        if (p >= 0) {
          c = gc_heap.lchunks[i];
          break;
        }
      }
    }
    for (i = 0; p < 0 && i < gc_heap.lchunks_n; i++) {
      ch = &gc_heap.chunks[gc_heap.lchunks[i]];
      if (PAGES_PER_CHUNK - ch->used >= n) {
        p = first_fit(ch->alloc, (uint32_t)n);
        if (p >= 0) {
          c = gc_heap.lchunks[i];
          break;
        }
      }
    }
    if (p < 0) {
      c = make_large_chunk();
      p = 0;
    }
    ch = &gc_heap.chunks[c];
    run = chunk_base(c) + ((size_t)p << PAGE_SHIFT);
    /* gc_heap_return's counts: an empty
     * chunk with nothing resident is no longer one, and the run's dirty
     * pages are no longer free. */
    if (ch->used == 0) {
      uint32_t w;
      uint64_t dirty_free = 0;
      for (w = 0; w < PAGE_WORDS; w++) {
        dirty_free |= ch->dirty_pages[w] & ~ch->alloc[w];
      }
      if (!dirty_free) {
        gc_heap.clean_empty_chunks--;
      }
    }
    bits_set(ch->alloc, (uint32_t)p, (uint32_t)n, 1);
    ch->used = (uint16_t)(ch->used + n);
    for (k = 0; k < n; k++) {
      uint32_t pg = (uint32_t)p + k;
      gc_heap.pages[c * PAGES_PER_CHUNK + pg] = (uint32_t)p + 1;
      if ((ch->dirty_pages[pg >> 6] >> (pg & 63)) & 1ULL) {
        if (!nozero) {
          memset(run + ((size_t)k << PAGE_SHIFT), 0, PAGE_SIZE);
        }
        gc_heap.free_resident_other -= PAGE_SIZE;
      }
    }
    bits_set(ch->dirty_pages, (uint32_t)p, (uint32_t)n, 1);
    return (AvantHeader *)(run + 8);
  }
  {
    uint64_t nch = (n + PAGES_PER_CHUNK - 1) / PAGES_PER_CHUNK;
    uint64_t c = gc_chunk_take(nch);
    uint64_t k;
    for (k = 0; k < nch; k++) {
      GcChunk *ch = &gc_heap.chunks[c + k];
      int dirty = ch->dirty;
      memset(&gc_heap.starts[(c + k) * CHUNK_START_WORDS], 0, CHUNK_START_WORDS * sizeof(uint64_t));
      memset(ch, 0, sizeof(GcChunk));
      ch->kind = k ? CHUNK_HUGE_CONT : CHUNK_HUGE;
      ch->head = k ? (uint32_t)c : (uint32_t)nch;
      if (dirty && !nozero) {
        uint64_t used = (n << PAGE_SHIFT) - k * (uint64_t)CHUNK_SIZE;
        memset(chunk_base(c + k), 0, (size_t)(used < CHUNK_SIZE ? used : CHUNK_SIZE));
      }
    }
    return (AvantHeader *)(chunk_base(c) + 8);
  }
}

/* A large-object chunk leaves gc_heap.lchunks (it is being decommitted). */
void gc_large_chunk_gone(uint64_t c) {
  uint32_t i;
  for (i = 0; i < gc_heap.lchunks_n; i++) {
    if (gc_heap.lchunks[i] == (uint32_t)c) {
      memmove(&gc_heap.lchunks[i], &gc_heap.lchunks[i + 1], (gc_heap.lchunks_n - i - 1) * sizeof(uint32_t));
      gc_heap.lchunks_n--;
      return;
    }
  }
}

/* Give back the run of the object (or spare) whose header is H: its
 * pages free in its chunk, or its huge run's chunks free. The memory stays
 * resident for reuse; a full collection's gc_heap_return gives back what stays
 * idle (an immediate madvise of runs of 64 KiB or more was tried: measured, it
 * made every reuse fault its pages in again, Json::ParseDom +53%, so returning
 * waits for the hysteresis). */
static void give_run(AvantHeader *h) {
  uint64_t c = chunk_index(h);
  GcChunk *ch = &gc_heap.chunks[c];
  uint64_t n = run_pages((size_t)h->size);
  start_bit_set(h, 0);
  if (ch->kind == CHUNK_LARGE) {
    uint32_t p = (uint32_t)((((uintptr_t)h - 8) >> PAGE_SHIFT) & (PAGES_PER_CHUNK - 1));
    uint32_t k;
    bits_set(ch->alloc, p, (uint32_t)n, 0);
    ch->used = (uint16_t)(ch->used - n);
    for (k = 0; k < n; k++) {
      gc_heap.pages[c * PAGES_PER_CHUNK + p + k] = 0;
    }
    memset(ch->freed_at + p, (uint8_t)gc_heap.return_clock, n);
    ch->idle = (uint32_t)gc_heap.return_clock;
    /* gc_heap_return's count: the run's pages are free and dirty
     * (take_run marks every page it hands out dirty). */
    gc_heap.free_resident_other += n << PAGE_SHIFT;
    return;
  }
  {
    uint64_t nch = ch->head;
    uint64_t k;
    for (k = 0; k < nch; k++) {
      gc_chunk_give(c + k);
    }
  }
}

/* The next large object in address order (spares skipped), or NULL. The
 * position moves past it before it is returned, so the caller may free
 * it. */
AvantHeader *gc_large_next(LargeIter *it) {
  uint64_t hw = gc_heap.committed >> CHUNK_SHIFT;
  while (it->c < hw) {
    GcChunk *ch = &gc_heap.chunks[it->c];
    if (ch->kind == CHUNK_HUGE) {
      AvantHeader *h = (AvantHeader *)(chunk_base(it->c) + 8);
      it->c += ch->head;
      it->p = 0;
      if (start_bit_at(h)) {
        return h;
      }
      continue;
    }
    if (ch->kind != CHUNK_LARGE) {
      it->c++;
      it->p = 0;
      continue;
    }
    while (it->p < PAGES_PER_CHUNK) {
      uint32_t p = it->p;
      uint64_t w = ch->alloc[p >> 6] >> (p & 63);
      if (!w) {
        it->p = (p | 63) + 1;
        continue;
      }
      if (!(w & 1ULL)) {
        it->p = p + (uint32_t)__builtin_ctzll(w);
        continue;
      }
      {
        AvantHeader *h = (AvantHeader *)(chunk_base(it->c) + ((size_t)p << PAGE_SHIFT) + 8);
        if (start_bit_at(h)) {
          it->p = p + (uint32_t)run_pages((size_t)h->size);
          return h;
        }
        /* A run without its start bit (the spare, or a run the verifier
         * holds, whose header page may be PROT_NONE): its length is the
         * page table's, not its header's. */
        {
          uint64_t base = it->c * PAGES_PER_CHUNK;
          uint32_t q = p + 1;
          while (q < PAGES_PER_CHUNK && gc_heap.pages[base + q] == p + 1) {
            q++;
          }
          it->p = q;
        }
      }
    }
    it->c++;
    it->p = 0;
  }
  return NULL;
}

static int gc_is_los_spare(const AvantHeader *h) {
  int i;
  for (i = 0; i < gc_heap.los_spare_n; i++) {
    if (gc_heap.los_spares[i] == h) {
      return 1;
    }
  }
  return 0;
}

uint64_t gc_los_spare_total_bytes(void) {
  return gc_heap.los_spare_bytes;
}

void gc_los_spare_drop(void) {
  int i;
  for (i = 0; i < gc_heap.los_spare_n; i++) {
    AvantHeader *s = gc_heap.los_spares[i];
    size_t bytes = gc_large_bytes(s);
    give_run(s);
    gc_heap.heap_bytes -= bytes;
    gc_heap.ctr.los.spare_dropped++;
    gc_heap.los_spares[i] = NULL;
  }
  gc_heap.los_spare_n = 0;
  gc_heap.los_spare_bytes = 0;
}

/* keep_bytes leaves the allocation charged, for the spare slot. */
static void account_large_gone(AvantHeader *h, int keep_bytes) {
  size_t bytes = gc_large_bytes(h);
  gc_heap.large_bytes -= bytes;
  if (h->flags & AVANT_FLAG_YOUNG) {
    if (gc_heap.young_large >= bytes) {
      gc_heap.young_large -= bytes;
    }
    if (gc_heap.young_large_n > 0) {
      gc_heap.young_large_n--;
    }
    avant_nursery_held = avant_nursery_held >= bytes ? avant_nursery_held - bytes : 0;
  } else if (gc_heap.mature_since_full >= bytes) {
    gc_heap.mature_since_full -= bytes;
  }
  if (!keep_bytes) {
    gc_heap.heap_bytes -= bytes;
  }
}

/* A dead object's run: held out of use under AVANT_GC_VERIFY (the
 * lost-reference check, gc_quarantine_run), else given back. */
static void free_run(AvantHeader *h) {
  if (!gc_quarantine_run(h)) {
    give_run(h);
  }
}

/* gc_quarantine_release's: the held run of H goes back now. */
void gc_large_give_held(AvantHeader *h) {
  give_run(h);
}

void gc_release_large(AvantHeader *h) {
  /* AVANT_GC_STRESS=1: the payload of a freed run is poisoned; a reused run is
   * zeroed again (take_run's dirty pages, the
   * spare's memset). */
  gc_poison(payload_of(h), (size_t)h->size);
  size_t rbytes = gc_large_bytes(h);
  int spare_max = LOS_SPARE_SINGLE_MAX;
  uint64_t spare_budget = LOS_SPARE_BUDGET;
  {
    int nt = 0;
    ThreadReg *t;
    for (t = gc_heap.threads; t; t = t->next) {
      nt++;
    }
    if (nt > 1) {
      spare_max = nt * 8;
      if (spare_max > LOS_SPARE_MAX) {
        spare_max = LOS_SPARE_MAX;
      }
      spare_budget = (uint64_t)nt * (256ull * 1024ull);
      if (spare_budget < LOS_SPARE_BUDGET) {
        spare_budget = LOS_SPARE_BUDGET;
      }
      if (spare_budget > LOS_SPARE_MT_BUDGET_MAX) {
        spare_budget = LOS_SPARE_MT_BUDGET_MAX;
      }
    }
  }
  int cache = (h->flags & AVANT_FLAG_YOUNG) &&
              (h->flags & AVANT_FLAG_PINNED) == 0 &&
              gc_heap.chunks[chunk_index(h)].kind == CHUNK_LARGE &&
              rbytes <= (1024ull * 1024ull) &&
              gc_heap.los_spare_n < spare_max &&
              gc_heap.los_spare_bytes + rbytes <= spare_budget &&
              !gc_heap.set.verify;
  account_large_gone(h, cache);
  if (cache) {
    start_bit_set(h, 0);
    gc_heap.los_spares[gc_heap.los_spare_n++] = h;
    gc_heap.los_spare_bytes += rbytes;
    gc_heap.ctr.los.spare_cached++;
  } else {
    free_run(h);
    gc_heap.ctr.los.freed++;
  }
}

static void note_live_sample(uint64_t live) {
  gc_heap.ctr.los.live_samples++;
  gc_heap.ctr.los.live_sum += live;
  if (live > gc_heap.ctr.los.live_peak) {
    gc_heap.ctr.los.live_peak = live;
  }
}

/* A young large object leaves the young generation:
 * YOUNG and its age bit SURVIVED are cleared and its bytes become mature
 * growth. One with reference fields joins the kept list, so the
 * remembered set holds it while its fields name young objects (the
 * frontier drops it at the next young collection otherwise). */
static void promote_young_large(AvantHeader *h) {
  size_t bytes = gc_large_bytes(h);
  gc_heap.ctr.los.promoted++;
  gc_heap.ctr.los.promoted_bytes += (uint64_t)bytes;
  gc_heap.ctr.prom.large += (uint64_t)bytes;
  gc_heap.promoted_since_full += (uint64_t)bytes;
  /* An object old from now on that no full collection marked. */
  gc_proof_grow(PROOF_PROMOTED);
  h->flags = (uint16_t)(h->flags & (uint16_t)~(AVANT_FLAG_YOUNG | AVANT_FLAG_SURVIVED));
  if (gc_heap.young_large >= bytes) {
    gc_heap.young_large -= bytes;
  }
  if (gc_heap.young_large_n > 0) {
    gc_heap.young_large_n--;
  }
  avant_nursery_held = avant_nursery_held >= bytes ? avant_nursery_held - bytes : 0;
  /* One a full collection left young (LARGE_STAMP_SEEN) is in the
   * live bytes that collection's trigger was made from: its promotion is
   * not growth since then. */
  if (!(((uint64_t *)h)[-1] & LARGE_STAMP_SEEN)) {
    gc_heap.mature_since_full += bytes;
  }
  if (h->type_id != AVANT_TYPE_BYTES) {
    gc_keep_add(payload_of(h));
  }
}

/* After a young collection's trace (young large objects die young). Every
 * large object is born young. An unreached young large object is freed at once
 * (or kept as the spare);
 * a reached one stays young at its first survival (SURVIVED marks it)
 * and is promoted at a later one once LARGE_AGE_BYTES of young
 * allocation passed since its birth (the stamp in
 * the run's padding, gc_heap.young_clock), or at once when the collection tenures
 * every survivor (a fixed AVANT_YOUNG_MB) or the object is pinned.
 * Before, LOS_KEEP promoted every young large object a heap field
 * reached at its first survival, and a stack-held working set as large
 * as the young budget was promoted too. With no young large object the
 * walk is skipped: the live sample is the bytes the trace
 * marked (gc_heap.young_large_live). */
void gc_reclaim_young_large(void) {
  LargeIter it;
  AvantHeader *h;
  gc_heap.young_large_new = 0;
  note_live_sample(gc_heap.young_large_live);
  if (gc_heap.young_large_n == 0) {
    return;
  }
  gc_large_iter_init(&it);
  while ((h = gc_large_next(&it))) {
    if ((h->flags & AVANT_FLAG_YOUNG) == 0) {
      continue;
    }
    if ((h->flags & (AVANT_FLAG_MARKED | AVANT_FLAG_PINNED)) == 0) {
      gc_release_large(h);
    } else if (/* A stress point (a collection at every helper call) makes no age
                * decision by bytes: the clock hardly moves between them. */
               (h->flags & AVANT_FLAG_PINNED) || gc_heap.force_tenure ||
               ((h->flags & AVANT_FLAG_SURVIVED) &&
                (gc_heap.stress_now ||
                 gc_heap.young_clock - (((uint64_t *)h)[-1] & ~LARGE_STAMP_SEEN) >=
                     (uint64_t)TUNE(large_age, LARGE_AGE_BYTES)))) {
      promote_young_large(h);
    } else {
      h->flags |= AVANT_FLAG_SURVIVED;
    }
  }
}

/* A full collection's sweep of the large objects: unmarked ones are
 * freed; survivors keep their generation (a young one stays young, with
 * its age), so young_large and its count are recounted here. */
void gc_sweep_large(void) {
  LargeIter it;
  AvantHeader *h;
  uint64_t live = 0;
  uint64_t plain = 0;
  gc_heap.young_large = 0;
  gc_heap.young_large_new = 0;
  gc_heap.young_large_n = 0;
  gc_large_iter_init(&it);
  while ((h = gc_large_next(&it))) {
    size_t bytes = gc_large_bytes(h);
    if (!full_marked(h)) {
      gc_poison(payload_of(h), (size_t)h->size);
      free_run(h);
      gc_heap.large_bytes -= bytes;
      gc_heap.heap_bytes -= bytes;
      gc_heap.ctr.los.freed++;
      continue;
    }
    live += (uint64_t)bytes;
    if (h->type_id == AVANT_TYPE_BYTES) {
      plain += (uint64_t)bytes;
    }
    if (h->flags & AVANT_FLAG_YOUNG) {
      gc_heap.young_large += (uint64_t)bytes;
      gc_heap.young_large_n++;
    }
  }
  gc_heap.plain_large_live = plain;
  note_live_sample(live);
}

void *gc_los_alloc(size_t payload, uint32_t type_id) {
  size_t bytes = (size_t)(run_pages(payload) << PAGE_SHIFT);
  /* Every large object is born young (once only
   * scalar ones were), except a mature-allocating
   * thread's and with the nursery off. */
  int young = !gc_heap.set.nursery_off && !gc_thread.alloc_mature;
  AvantHeader *h = NULL;
  uint64_t want_pages = run_pages(payload);
  int hit_idx = -1;
  {
    int si;
    for (si = 0; si < gc_heap.los_spare_n; si++) {
      if (run_pages((size_t)gc_heap.los_spares[si]->size) == want_pages) {
        hit_idx = si;
        break;
      }
    }
  }
  if (gc_heap.set.heap_max && hit_idx < 0 && gc_heap.heap_bytes + bytes > gc_heap.set.heap_max) {
    if (gc_heap.los_spare_n > 0) {
      gc_los_spare_drop();
    }
  }
  if (gc_heap.set.heap_max && hit_idx < 0 && gc_heap.heap_bytes + bytes > gc_heap.set.heap_max) {
    if (gc_thread.nogc || gc_thread.hold) {
      /* Inside a no-GC region the allocation proceeds past the
       * limit and the collection runs after the region, unless the
       * region alone is over the limit. */
      gc_region_limit_check(bytes);
      gc_limit_collect_pending();
    } else {
      gc_collect(GC_FULL, 1, GC_WHY_LIMIT);
      if (gc_heap.heap_bytes + bytes > gc_heap.set.heap_max) {
        gc_heap_limit_stop();
      }
    }
  }
  gc_heap.ctr.los.allocs++;
  gc_heap.ctr.los.alloc_bytes += (uint64_t)bytes;
  if (young) {
    gc_young_start_large((uint64_t)bytes);
  }
  {
    int bucket = payload < 16384 ? 0 : payload < 65536 ? 1 : payload < 262144 ? 2 : payload < 1048576 ? 3 : payload < 4194304 ? 4 : 5;
    gc_heap.ctr.los.hist[bucket]++;
    if (type_id == AVANT_TYPE_BYTES && align_up(sizeof(AvantHeader) + payload) <= LOS_LIMIT) {
      gc_heap.ctr.los.scalar_allocs++;
      gc_heap.ctr.los.scalar_bytes += (uint64_t)bytes;
    } else {
      gc_heap.ctr.los.big_allocs++;
      gc_heap.ctr.los.big_bytes += (uint64_t)bytes;
    }
    if (young) {
      gc_heap.ctr.los.young_allocs++;
      gc_heap.ctr.los.young_bytes += (uint64_t)bytes;
    } else {
      gc_heap.ctr.los.mature_allocs++;
      gc_heap.ctr.los.mature_bytes += (uint64_t)bytes;
    }
  }
  int nozero = gc_thread.los_nozero && type_id == AVANT_TYPE_BYTES;
  gc_thread.los_nozero = 0;
  if (hit_idx >= 0) {
    h = gc_heap.los_spares[hit_idx];
    gc_heap.los_spare_bytes -= gc_large_bytes(h);
    gc_heap.los_spare_n--;
    if (hit_idx < gc_heap.los_spare_n) {
      gc_heap.los_spares[hit_idx] = gc_heap.los_spares[gc_heap.los_spare_n];
    }
    gc_heap.los_spares[gc_heap.los_spare_n] = NULL;
    if (!nozero) {
      memset(payload_of(h), 0, payload);
    }
    gc_heap.ctr.los.spare_hits++;
  } else {
    h = take_run(payload, nozero);
    gc_heap.heap_bytes += bytes;
    gc_note_cycle_peak();
    gc_heap.ctr.los.callocs++;
  }
  h->size = (uint32_t)payload;
  h->type_id = (uint16_t)type_id;
  h->flags = (uint16_t)(AVANT_FLAG_HEAP | AVANT_FLAG_LARGE);
  start_bit_set_mt(h);
  /* A carded object starts with clear cards (a freed run's may be left
   * marked). */
  if (gc_carded(h) && payload) {
    gc_cards_clear(payload_of(h));
  }
  gc_heap.large_bytes += bytes;
  if (young) {
    h->flags |= AVANT_FLAG_YOUNG;
    /* Its birth on the young-allocation clock, in the run's
     * padding before the header. */
    ((uint64_t *)h)[-1] = gc_heap.young_clock + (avant_nursery_held > gc_heap.young_carried
                                                     ? avant_nursery_held - gc_heap.young_carried
                                                     : 0);
    gc_heap.young_large += bytes;
    gc_heap.young_large_new += bytes;
    gc_heap.young_large_n++;
    /* The one young budget. */
    avant_nursery_held += bytes;
  } else {
    gc_heap.mature_since_full += bytes;
    /* A large object born old. */
    gc_proof_grow(PROOF_MATURE);
  }
  if (gc_heap.set.verify) {
    gc_verify_large_born(h);
  }
  gc_note_peak();
  return payload_of(h);
}

/* Shrink the large object H in place to NEW_SIZE payload bytes (no larger
 * than its size): the pages past the new run go back to its chunk, a huge
 * run's whole chunks past it are given back, and its charge falls by the
 * run bytes it no longer holds. Under AVANT_GC_STRESS the bytes past
 * NEW_SIZE are poisoned. */
static void trim_run(AvantHeader *h, size_t new_size) {
  uint64_t c = chunk_index(h);
  GcChunk *ch = &gc_heap.chunks[c];
  uint64_t n_old = run_pages((size_t)h->size);
  uint64_t n_new = run_pages(new_size);
  size_t gone = (size_t)((n_old - n_new) << PAGE_SHIFT);
  gc_poison((uint8_t *)payload_of(h) + new_size, (size_t)h->size - new_size);
  h->size = (uint32_t)new_size;
  if (n_new == n_old) {
    return;
  }
  if (ch->kind == CHUNK_LARGE) {
    uint32_t p = (uint32_t)((((uintptr_t)h - 8) >> PAGE_SHIFT) & (PAGES_PER_CHUNK - 1)) + (uint32_t)n_new;
    uint32_t n = (uint32_t)(n_old - n_new);
    uint32_t k;
    bits_set(ch->alloc, p, n, 0);
    ch->used = (uint16_t)(ch->used - n);
    for (k = 0; k < n; k++) {
      gc_heap.pages[c * PAGES_PER_CHUNK + p + k] = 0;
    }
    memset(ch->freed_at + p, (uint8_t)gc_heap.return_clock, n);
    ch->idle = (uint32_t)gc_heap.return_clock;
    /* gc_heap_return's count: the pages given back are free and
     * dirty. */
    gc_heap.free_resident_other += (uint64_t)n << PAGE_SHIFT;
  } else {
    uint64_t nch = ch->head;
    uint64_t keep = (n_new + PAGES_PER_CHUNK - 1) / PAGES_PER_CHUNK;
    uint64_t k;
    for (k = keep; k < nch; k++) {
      gc_chunk_give(c + k);
    }
    ch->head = (uint32_t)keep;
  }
  gc_heap.large_bytes -= gone;
  gc_heap.heap_bytes -= gone;
  if (h->flags & AVANT_FLAG_YOUNG) {
    gc_heap.young_large = gc_heap.young_large >= gone ? gc_heap.young_large - gone : 0;
    avant_nursery_held = avant_nursery_held >= gone ? avant_nursery_held - gone : 0;
  } else if (gc_heap.mature_since_full >= gone) {
    gc_heap.mature_since_full -= gone;
  }
  gc_heap.ctr.los.trims++;
  gc_heap.ctr.los.trim_bytes += (uint64_t)gone;
}

/* A runtime helper that owns the large Bytes object PAYLOAD (no other
 * reference to it is used again, and its bytes past NEW_SIZE are not
 * read) keeps only its first NEW_SIZE bytes (a dead
 * Buf's storage becomes its string; a parsed document's pool keeps
 * what the parse used). Returns 1 when PAYLOAD was trimmed, 0 when it is
 * not a large, unpinned Bytes object, or NEW_SIZE is larger than its size, or
 * NEW_SIZE is under SCALAR_LOS_MIN (an object that small is allocated in
 * a block, and a page run kept for it would waste most of a page;
 * nothing changes then). Takes the world lock; not a collecting call
 * (a large object never moves, so PAYLOAD stays valid if the lock wait
 * lets another thread collect). Hidden. */
__attribute__((visibility("hidden"))) int avant_gc_large_trim(void *payload, uint64_t new_size) {
  AvantHeader *h;
  int done = 0;
  if (!payload || new_size < SCALAR_LOS_MIN) {
    return 0;
  }
  /* Same-page-count shrink of a live young Bytes object changes no chunk
   * bitmaps or heap accounting; update h->size without taking gc_heap.world
   * (skipped under AVANT_GC_STRESS so the stress point still runs). */
  if (__builtin_expect(!gc_heap.set.stress && atomic_load_explicit(&g_avant_shared, memory_order_acquire) == 0, 1)) {
    h = (AvantHeader *)payload - 1;
    if ((h->flags & (AVANT_FLAG_HEAP | AVANT_FLAG_LARGE | AVANT_FLAG_PINNED | AVANT_FLAG_YOUNG)) ==
            (AVANT_FLAG_HEAP | AVANT_FLAG_LARGE | AVANT_FLAG_YOUNG) &&
        h->type_id == AVANT_TYPE_BYTES && new_size <= (uint64_t)h->size &&
        run_pages((size_t)new_size) == run_pages((size_t)h->size) && !gc_is_local_pinned(payload)) {
      h->size = (uint32_t)new_size;
      return 1;
    }
  }
  /* It lowers the young budget's held bytes: the inline path's are
   * counted first (gc_alloc_sync). */
  gc_alloc_sync();
  gc_lock(&gc_heap.world);
  /* Under AVANT_GC_STRESS=1 the lock's wait collects once: another
   * thread may collect while this one waits for the lock (gc_lock waits
   * natively), so what the caller keeps across this call, but the large
   * PAYLOAD, must be a handle, and one thread never shows it (it never
   * waits). The stress mode makes that collection itself, under the lock
   * as at every allocation, so a missing handle meets a moved or freed
   * object with one thread too. */
  if (__builtin_expect(gc_heap.set.stress, 0)) {
    gc_stress_point();
  }
  h = (AvantHeader *)payload - 1;
  if ((h->flags & (AVANT_FLAG_HEAP | AVANT_FLAG_LARGE | AVANT_FLAG_PINNED)) == (AVANT_FLAG_HEAP | AVANT_FLAG_LARGE) &&
      h->type_id == AVANT_TYPE_BYTES && new_size <= (uint64_t)h->size && !gc_is_los_spare(h) && !gc_is_any_thread_local_pinned(payload)) {
    if (!(h->flags & AVANT_FLAG_YOUNG)) {
      gc_verify_rebase = 1;
    }
    trim_run(h, (size_t)new_size);
    done = 1;
  }
  pthread_mutex_unlock(&gc_heap.world);
  return done;
}

static int thread_roots_name(const uint8_t *lo, const uint8_t *hi);

/* Grow the young large object H in place to NEW_SIZE payload bytes (more
 * than its size), when the pages after its run are free: the rest of its
 * large-object chunk, or the chunks after a huge run (free ones, or new
 * ones past the high-water mark), as a realloc that finds room after the
 * block. The added bytes are zeroed unless NOZERO (a type with no
 * reference word whose caller writes them before reading). Returns 1 when
 * grown, 0 when the room is not there (nothing changed). */
static int extend_run(AvantHeader *h, size_t new_size, int nozero) {
  uint64_t c = chunk_index(h);
  GcChunk *ch = &gc_heap.chunks[c];
  uint64_t n_old = run_pages((size_t)h->size);
  uint64_t n_new = run_pages(new_size);
  uint8_t *run = (uint8_t *)h - 8;
  size_t added = (size_t)((n_new - n_old) << PAGE_SHIFT);
  if (ch->kind == CHUNK_LARGE) {
    uint32_t p = (uint32_t)((((uintptr_t)h - 8) >> PAGE_SHIFT) & (PAGES_PER_CHUNK - 1));
    uint32_t k;
    if (p + n_new > PAGES_PER_CHUNK) {
      return 0;
    }
    for (k = (uint32_t)n_old; k < n_new; k++) {
      uint32_t pg = p + k;
      if ((ch->alloc[pg >> 6] >> (pg & 63)) & 1ULL) {
        return 0;
      }
    }
    for (k = (uint32_t)n_old; k < n_new; k++) {
      uint32_t pg = p + k;
      gc_heap.pages[c * PAGES_PER_CHUNK + pg] = p + 1;
      if ((ch->dirty_pages[pg >> 6] >> (pg & 63)) & 1ULL) {
        if (!nozero) {
          memset(run + ((size_t)k << PAGE_SHIFT), 0, PAGE_SIZE);
        }
        gc_heap.free_resident_other -= PAGE_SIZE;
      }
    }
    bits_set(ch->alloc, p + (uint32_t)n_old, (uint32_t)(n_new - n_old), 1);
    bits_set(ch->dirty_pages, p + (uint32_t)n_old, (uint32_t)(n_new - n_old), 1);
    ch->used = (uint16_t)(ch->used + (n_new - n_old));
  } else if (ch->kind == CHUNK_HUGE) {
    uint64_t nch = ch->head;
    uint64_t nch_new = (n_new + PAGES_PER_CHUNK - 1) / PAGES_PER_CHUNK;
    uint64_t k;
    if (nch_new > nch && !gc_chunk_take_at(c + nch, nch_new - nch)) {
      return 0;
    }
    /* The old last chunk's pages past the old run (a reused chunk's may
     * hold anything), then the new chunks. */
    if (!nozero) {
      size_t from = (size_t)(n_old << PAGE_SHIFT);
      size_t to = (size_t)(nch << CHUNK_SHIFT);
      if ((size_t)(n_new << PAGE_SHIFT) < to) {
        to = (size_t)(n_new << PAGE_SHIFT);
      }
      if (to > from) {
        memset(run + from, 0, to - from);
      }
    }
    for (k = nch; k < nch_new; k++) {
      GcChunk *ck = &gc_heap.chunks[c + k];
      int dirty = ck->dirty;
      memset(&gc_heap.starts[(c + k) * CHUNK_START_WORDS], 0, CHUNK_START_WORDS * sizeof(uint64_t));
      memset(ck, 0, sizeof(GcChunk));
      ck->kind = CHUNK_HUGE_CONT;
      ck->head = (uint32_t)c;
      if (dirty && !nozero) {
        uint64_t used = (n_new << PAGE_SHIFT) - k * (uint64_t)CHUNK_SIZE;
        memset(chunk_base(c + k), 0, (size_t)(used < CHUNK_SIZE ? used : CHUNK_SIZE));
      }
    }
    ch->head = (uint32_t)nch_new;
  } else {
    return 0;
  }
  /* The old run's bytes past its payload become payload too, and nothing
   * zeroed them: a run is zeroed over its payload only when it is reused
   * at once for an object of its size (the spare, gc_los_alloc), and a
   * byte buffer's run not at all, so they hold what the pages held
   * before, such as a freed pointer buffer's words. In a buffer of
   * references the collector would read them as references (a stale
   * one names freed memory, or keeps a dead object alive). */
  if (!nozero) {
    size_t from = sizeof(AvantHeader) + 8 + (size_t)h->size;
    size_t to = (size_t)(n_old << PAGE_SHIFT);
    if (sizeof(AvantHeader) + 8 + new_size < to) {
      to = sizeof(AvantHeader) + 8 + new_size;
    }
    if (to > from) {
      memset(run + from, 0, to - from);
    }
  }
  h->size = (uint32_t)new_size;
  gc_heap.heap_bytes += added;
  gc_note_cycle_peak();
  gc_heap.large_bytes += added;
  gc_heap.young_large += added;
  gc_heap.young_large_new += added;
  /* The young budget, as an allocation of the added bytes. */
  avant_nursery_held += added;
  gc_note_peak();
  return 1;
}

/* A runtime helper growing a buffer (an array's or a Buf's storage) asks
 * for PAYLOAD, a large object it alone names, to be NEW_SIZE bytes long
 * in place first: 1 when it was (avant_gc_large_extend's room is there),
 * 0 when the helper allocates and copies as before. Only a young,
 * unpinned object in a program that is not shared, outside a collection,
 * the check modes (the verifier's paged storage and quarantines, the
 * stress mode's collection at every allocation) and a heap limit.
 * Before, every growth past a few kilobytes took fresh storage and copied
 * (Binarytrees::Arena's arena grown by push to 25 MB: 161,787 page
 * faults, against 12,400 for C and Rust, whose realloc grows in place).
 * Takes the world lock; not a collecting call. Hidden. */
__attribute__((visibility("hidden"))) int avant_gc_large_extend(void *payload, uint64_t new_size, int nozero) {
  AvantHeader *h;
  int done = 0;
  if (!payload || new_size > UINT32_MAX || gc_heap.set.verify || gc_heap.set.stress || gc_heap.set.heap_max ||
      atomic_load_explicit(&g_avant_shared, memory_order_acquire) != 0 || gc_thread.collecting) {
    return 0;
  }
  h = (AvantHeader *)payload - 1;
  if ((h->flags & (AVANT_FLAG_HEAP | AVANT_FLAG_LARGE | AVANT_FLAG_PINNED | AVANT_FLAG_YOUNG)) !=
          (AVANT_FLAG_HEAP | AVANT_FLAG_LARGE | AVANT_FLAG_YOUNG) ||
      new_size <= (uint64_t)h->size) {
    return 0;
  }
  gc_alloc_sync();
  gc_lock(&gc_heap.world);
  /* Not when a root of this thread names the storage: a place the
   * program formed before the growth (`b[3] += f(b)`) is stored through
   * after it, into the old storage, which a growth by copy leaves behind;
   * grown in place it would land in the live one, and the result would
   * hang on where the pages lie. */
  size_t delta = (size_t)new_size - (size_t)h->size;
  if (atomic_load_explicit(&g_avant_shared, memory_order_acquire) == 0 && !gc_is_los_spare(h) &&
      (gc_heap.young_large <= gc_large_bytes(h) ||
       (gc_heap.young_large < avant_young_bytes && delta < avant_young_bytes - gc_heap.young_large)) &&
      !thread_roots_name((const uint8_t *)payload, (const uint8_t *)payload + h->size)) {
    done = extend_run(h, (size_t)new_size, nozero);
  }
  pthread_mutex_unlock(&gc_heap.world);
  return done;
}

/* Whether a root of this thread names an address inside [LO, HI): a
 * slot of its frame chain (generated code's frames, user C's, runtime C's
 * handle scopes) or a runtime root. */
static int thread_roots_name(const uint8_t *lo, const uint8_t *hi) {
  uint32_t i;
  EACH_FRAME_SLOT(avant_gc_top, slot, {
    const uint8_t *v = slot ? (const uint8_t *)*slot : NULL;
    if (v >= lo && v < hi) {
      return 1;
    }
  });
  for (i = 0; i < gc_thread.nroots; i++) {
    const uint8_t *v = (const uint8_t *)*gc_thread.roots[i];
    if (v >= lo && v < hi) {
      return 1;
    }
  }
  uint32_t pn = atomic_load_explicit(&gc_thread.local_pin_n, memory_order_relaxed);
  for (i = 0; i < pn; i++) {
    const uint8_t *v = (const uint8_t *)atomic_load_explicit(&gc_thread.local_pins[i], memory_order_relaxed);
    if (v >= lo && v < hi) {
      return 1;
    }
  }
  return 0;
}

int gc_rooted(void *payload) {
  const AvantHeader *h;
  if (!payload) {
    return 0;
  }
  h = (const AvantHeader *)payload - 1;
  return thread_roots_name((const uint8_t *)payload, (const uint8_t *)payload + h->size);
}

/* A growth replaced the large buffer PAYLOAD and no
 * longer names it: free it now instead of at the next collection, so a
 * doubling buffer's earlier copies neither hold memory nor fill the young
 * budget (whose collections age the live buffer into mature space).
 * It stays for the collector when anything else might still name it: a
 * root of this thread (a generated-code slot holding its data pointer
 * across the call, as `b[i] += f()` does, or a runtime C handle), a pin,
 * another thread (a shared program), or when it is mature with reference
 * fields (the remembered set and the cards may hold it), or is
 * remembered at all (the young collection reads the set's entries
 * without a lookup, rem_entry_check), the spare, or a
 * collection is running. Returns 1 when freed. Under AVANT_GC_VERIFY=1
 * the freed run is held and protected at once until the next collection
 * begins: a pointer into it faults and is reported
 * as DROP says (1: a Buf's storage, a pointer from avant_buf_bytes; 2:
 * another runtime buffer). Takes the world lock; not a collecting call.
 * Hidden. */
/* A test's hook: a fixture's C may define it to run code where the world
 * lock is about to be taken in avant_gc_large_drop (STEP 0), as a
 * contended lock's wait would (gc_lock waits natively, so another thread
 * may register and collect meanwhile), and to see whether the drop then
 * freed the buffer (STEP 1, DONE). Undefined in a program, it is a null
 * address and costs one test of it a call. */
extern void avant_gc_test_drop_hook(int step, int done) __attribute__((weak));

__attribute__((visibility("hidden"))) int avant_gc_large_drop(void *payload, int drop) {
  gc_alloc_sync();
  AvantHeader *h;
  int done = 0;
  if (!payload || atomic_load_explicit(&g_avant_shared, memory_order_acquire) != 0 || gc_thread.collecting) {
    return 0;
  }
  /* A small buffer is never dropped: read before the lock, while no
   * collection can have run. */
  h = (AvantHeader *)payload - 1;
  if (!(h->flags & AVANT_FLAG_LARGE)) {
    return 0;
  }
  /* A contended lock is waited for natively: a thread that registers
   * meanwhile (a C thread's first callback) completes its handshake
   * there, so the program may be shared when the lock is held, and that
   * thread may have collected (freed or moved the buffer). The flag is
   * read again under the lock, where no registration completes, before
   * the buffer is. */
  if (avant_gc_test_drop_hook) {
    avant_gc_test_drop_hook(0, 0);
  }
  gc_lock(&gc_heap.world);
  if (atomic_load_explicit(&g_avant_shared, memory_order_acquire) != 0) {
    pthread_mutex_unlock(&gc_heap.world);
    if (avant_gc_test_drop_hook) {
      avant_gc_test_drop_hook(1, 0);
    }
    return 0;
  }
  if ((h->flags & (AVANT_FLAG_HEAP | AVANT_FLAG_LARGE | AVANT_FLAG_PINNED)) == (AVANT_FLAG_HEAP | AVANT_FLAG_LARGE) &&
      ((h->flags & AVANT_FLAG_YOUNG) || h->type_id == AVANT_TYPE_BYTES) &&
      !(h->flags & (AVANT_FLAG_REM | AVANT_FLAG_REMC)) && !gc_is_los_spare(h) &&
      !thread_roots_name((const uint8_t *)payload, (const uint8_t *)payload + h->size)) {
    uint64_t bytes = (uint64_t)gc_large_bytes(h);
    if (!(h->flags & AVANT_FLAG_YOUNG)) {
      gc_verify_rebase = 1;
      /* An old object freed outside a collection: what the proof
       * saved may name it. */
      gc_proof_break(PROOF_FREED);
      if (gc_heap.set.verify) {
        gc_verify_proof_gone(h);
      }
    }
    gc_release_large(h);
    if (gc_heap.set.verify) {
      gc_quarantine_drop_seal(h, drop);
    }
    gc_heap.ctr.los.drops++;
    gc_heap.ctr.los.drop_bytes += bytes;
    done = 1;
  }
  pthread_mutex_unlock(&gc_heap.world);
  if (avant_gc_test_drop_hook) {
    avant_gc_test_drop_hook(1, done);
  }
  return done;
}
