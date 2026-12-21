#define _GNU_SOURCE
#define _DEFAULT_SOURCE

#include "avant_gc_internal.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <time.h>

/* The heap's shape (the reservation, chunks and side
 * tables): the reserved range and its block supply, the
 * spaces' block lists, object starts and line marks, object lookup (is
 * a word a heap payload, which object holds an address), the forwarding
 * table, the mark work list, and the type maps every tracer reads
 * through EACH_REF_SLOT. Also the collector's two error helpers. */

/* The collector's state (avant_gc_internal.h). Zero-initialized, so the
 * type tables stay in .bss; the fields whose start value is not zero are
 * set by gc_heap_static_init before main runs (and before any other
 * constructor of the runtime could allocate or lock). */
GcHeap gc_heap;

__attribute__((constructor(101))) static void gc_heap_static_init(void) {
  pthread_mutex_init(&gc_heap.world, NULL);
  pthread_mutex_init(&gc_heap.threads_mu, NULL);
  pthread_mutex_init(&gc_heap.hs_mu, NULL);
  {
    /* The handshake's stall report under AVANT_GC_VERIFY waits on this
     * variable with a deadline (hs_wait_verify): on CLOCK_MONOTONIC, so a
     * step of the wall clock does not move the report (as std.http's
     * WsClient.cond). */
    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
    pthread_cond_init(&gc_heap.hs_stopped_cv, &ca);
    pthread_condattr_destroy(&ca);
  }
  pthread_cond_init(&gc_heap.hs_resume_cv, NULL);
  gc_heap.full_trigger = FULL_TRIGGER_MIN;
  gc_heap.set.defrag = 1;
}

/* Whether payload word W of an object with header H is a reference slot
 * by its type map (the verifier's inverse question). */
int gc_type_word_is_ref(const AvantHeader *h, size_t w) {
  uint32_t id = h->type_id;
  if (id == AVANT_TYPE_PTRS) {
    return 1;
  }
  if (id == AVANT_TYPE_BYTES || id >= MAX_TYPES || !gc_heap.type_set[id]) {
    return 0;
  }
  const TypeMap *m = &gc_heap.types[id];
  if (m->stride) {
    w %= m->stride;
  }
  if (w / 64 >= m->nchunks) {
    return 0;
  }
  return (m->words[w / 64] >> (w % 64)) & 1u;
}

/* gc_heap.refs[ID] from the type's map (EACH_REF_SLOT): the list of a
 * small record's reference words, or
 * TYPE_REFS_WALK; with TYPE_REFS_CARD and the element's size for a type
 * whose large objects are carded (a pointer buffer, an element buffer
 * with a reference word). Called whenever the map of ID changes, and
 * once for AVANT_TYPE_PTRS (gc_init_slow); every map is registered
 * before an object of its type is allocated, so no object changes from
 * remembered whole (REM) to carded (REMC) on its way. */
void gc_type_refs_update(uint32_t id) {
  uint64_t d = 0;
  unsigned n = 0;
  uint32_t c;
  const TypeMap *m;
  if (id > 65535u) {
    return;
  }
  if (id == AVANT_TYPE_PTRS) {
    gc_heap.refs[id] = TYPE_REFS_WALK | TYPE_REFS_CARD | ((uint64_t)sizeof(void *) << TYPE_REFS_SPAN_SHIFT);
    return;
  }
  if (id == AVANT_TYPE_BYTES || id >= MAX_TYPES || !gc_heap.type_set[id]) {
    gc_heap.refs[id] = 0;
    return;
  }
  m = &gc_heap.types[id];
  if (m->stride) {
    gc_heap.refs[id] = m->nrefs ? TYPE_REFS_WALK | TYPE_REFS_CARD |
                                      ((uint64_t)m->stride * sizeof(void *) << TYPE_REFS_SPAN_SHIFT)
                                : TYPE_REFS_WALK;
    return;
  }
  for (c = 0; c < m->nchunks; c++) {
    uint64_t w = m->words[c];
    while (w) {
      uint64_t i = (uint64_t)c * 64 + (uint64_t)__builtin_ctzll(w);
      w &= w - 1;
      if (n == TYPE_REFS_MAX || i > 255) {
        gc_heap.refs[id] = TYPE_REFS_WALK;
        return;
      }
      n++;
      d |= i << (8 * n);
    }
  }
  gc_heap.refs[id] = d | n;
}

void gc_die(const char *msg) {
  fprintf(stderr, "avant runtime: %s\n", msg);
  abort();
}

void *gc_xrealloc(void *p, size_t n) {
  void *q = realloc(p, n);
  if (!q) {
    gc_stop("out of memory");
  }
  return q;
}

void gc_work_push(void *p) {
  if (gc_heap.work_n == gc_heap.work_cap) {
    gc_heap.work_cap = gc_heap.work_cap ? gc_heap.work_cap * 2 : 256;
    gc_heap.work = gc_xrealloc(gc_heap.work, gc_heap.work_cap * sizeof(void *));
  }
  gc_heap.work[gc_heap.work_n++] = p;
  if (gc_heap.work_n > gc_heap.work_hw) {
    gc_heap.work_hw = gc_heap.work_n;
  }
}

/* The collector's side arrays give back what they no longer use. Each
 * grows by doubling when a collection (or the barrier, for the
 * remembered set and the proof's holders) fills it, and was never
 * shrunk: a program whose build phase noted a million survivors kept its
 * noted list, the work list of one full mark of a wide array, its
 * remembered set and its holders list resident to its exit (Graph::BFS:
 * about 11 MB of its 139 MB, through its whole search phase). The
 * arrays keep their capacity (no realloc: nothing moves, and the next
 * growth costs what it did). At the end of a collection, each array that
 * kind of collection uses settles (side_settle): the pages past what it
 * keeps (the most this collection used of it, or half of what it kept
 * before, so the kept part halves over collections that use less, and a
 * program whose collections alternate between a large and a small use
 * keeps half the large one's pages) are given back with MADV_DONTNEED
 * when at least SIDE_RELEASE_MIN of them may be resident; they fault in
 * again as zero pages if a later collection reaches them. A steady
 * program uses what it used before and gives back nothing. How much of
 * an array may be resident is counted from its start: its capacity when
 * it grew or moved (realloc copies the old part), the deepest use since
 * the last release otherwise, so a settle that finds nothing past the
 * kept part makes no call. The pages given back lie inside the array's
 * own storage (its start rounded up to a page, its end rounded down), so
 * the allocator's headers on either side are never touched. */
#define SIDE_RELEASE_MIN (512ull * 1024ull)

void gc_side_use(int which, uint64_t bytes) {
  GcSide *u = &gc_heap.side[which];
  if (bytes > u->peak) {
    u->peak = bytes;
  }
}

static void side_settle(int which, void *v, uint64_t cap, uint64_t used) {
  GcSide *u = &gc_heap.side[which];
  uint64_t keep;
  uintptr_t lo, hi;
  if (used < u->peak) {
    used = u->peak;
  }
  u->peak = 0;
  keep = used > u->prev / 2 ? used : u->prev / 2;
  u->prev = keep;
  if (v != u->seen || cap != u->seen_cap) {
    u->seen = v;
    u->seen_cap = cap;
    u->touched = cap;
  } else if (used > u->touched) {
    u->touched = used;
  }
  if (!v || u->touched <= keep || u->touched - keep < SIDE_RELEASE_MIN) {
    return;
  }
  lo = ((uintptr_t)v + keep + PAGE_SIZE - 1) & ~(uintptr_t)(PAGE_SIZE - 1);
  hi = ((uintptr_t)v + (u->touched < cap ? u->touched : cap)) & ~(uintptr_t)(PAGE_SIZE - 1);
  if (hi > lo) {
    (void)madvise((void *)lo, hi - lo, MADV_DONTNEED);
  }
  u->touched = keep;
}

/* At the end of a collection (gc_collect): the side arrays its kind uses
 * settle. A young collection uses the noted list, the work list (whose
 * entries are noted entries: at most the noted list's use besides a full
 * mark's deepest point, work_hw), the remembered set (its entries since
 * the last collection) and the keep list; a full one the work list, the
 * remembered set (scrubbed) and the proof's holders (logged since the
 * last full collection). An array is settled only by the kind that uses
 * it, so a young collection's noted list is not given back by the full
 * collection after it. */
void gc_side_settle(int full) {
  const uint64_t w = sizeof(void *);
  uint64_t noted = (uint64_t)gc_heap.noted_n * w;
  uint64_t work = (uint64_t)gc_heap.work_hw * w;
  if (gc_heap.side[GC_SIDE_NOTED].peak > noted) {
    noted = gc_heap.side[GC_SIDE_NOTED].peak;
  }
  gc_heap.work_hw = gc_heap.work_n;
  if (!full) {
    side_settle(GC_SIDE_NOTED, gc_heap.noted, (uint64_t)gc_heap.noted_cap * w, noted);
    side_settle(GC_SIDE_KEEP, gc_heap.keep, (uint64_t)gc_heap.keep_cap * w, (uint64_t)gc_heap.keep_n * w);
    if (noted > work) {
      work = noted;
    }
  } else {
    side_settle(GC_SIDE_HOLDERS, gc_heap.proof.holders, (uint64_t)gc_heap.proof.holders_cap * w,
                (uint64_t)gc_heap.proof.holders_n * w);
  }
  side_settle(GC_SIDE_WORK, gc_heap.work, (uint64_t)gc_heap.work_cap * w, work);
  side_settle(GC_SIDE_REM, gc_heap.remset, (uint64_t)gc_heap.rem_cap * w, (uint64_t)gc_heap.rem_n * w);
}

/* Reserve LEN bytes of address space, PROT_NONE and MAP_NORESERVE: no
 * memory and (under vm.overcommit_memory=2) no commit charge until a
 * part is made read-write. */
static void *reserve(uint64_t len) {
  void *p = mmap(NULL, (size_t)len, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  return p == MAP_FAILED ? NULL : p;
}

static void unreserve(void *p, uint64_t len) {
  if (p) {
    munmap(p, (size_t)len);
  }
}

/* One attempt at a reservation of BYTES (a multiple of CHUNK_SIZE):
 * the data range, 4 MiB aligned (over-reserved by one chunk, the excess
 * returned), and the six side tables and the chunk map at their
 * ratios (records 1/512, start bits 1/64, mark bits 1/64, line marks
 * 1/256, the large-object page table 1/1024, the card table 1/CARD_SIZE, the
 * map one GcChunk per chunk). All or nothing. */
static int reserve_all(uint64_t bytes) {
  uint64_t nblocks = bytes >> BLOCK_SHIFT;
  uint64_t nchunks = bytes >> CHUNK_SHIFT;
  uint64_t rec_len = nblocks * sizeof(Block);
  uint64_t st_len = nblocks * START_WORDS * sizeof(uint64_t);
  uint64_t ln_len = nblocks * LINES_PER_BLOCK;
  uint64_t pg_len = (bytes >> PAGE_SHIFT) * sizeof(uint32_t);
  uint64_t cd_len = bytes >> CARD_SHIFT;
  uint64_t ch_len = (nchunks * sizeof(GcChunk) + 4095) & ~(uint64_t)4095;
  uint8_t *raw = reserve(bytes + CHUNK_SIZE);
  void *rec = raw ? reserve(rec_len) : NULL;
  void *st = rec ? reserve(st_len) : NULL;
  void *mk = st ? reserve(st_len) : NULL;
  void *ln = mk ? reserve(ln_len) : NULL;
  void *pg = ln ? reserve(pg_len) : NULL;
  void *cd = pg ? reserve(cd_len) : NULL;
  void *ch = cd ? reserve(ch_len) : NULL;
  if (!ch) {
    unreserve(raw, bytes + CHUNK_SIZE);
    unreserve(rec, rec_len);
    unreserve(st, st_len);
    unreserve(mk, st_len);
    unreserve(ln, ln_len);
    unreserve(pg, pg_len);
    unreserve(cd, cd_len);
    unreserve(ch, ch_len);
    return 0;
  }
  {
    uint8_t *base = (uint8_t *)(((uintptr_t)raw + CHUNK_SIZE - 1) & ~(uintptr_t)(CHUNK_SIZE - 1));
    uint64_t head = (uint64_t)(base - raw);
    if (head) {
      munmap(raw, (size_t)head);
    }
    if (CHUNK_SIZE - head) {
      munmap(base + bytes, (size_t)(CHUNK_SIZE - head));
    }
    gc_heap.base = base;
  }
  /* Forwarding in the header holds an address in 48 bits
   * (gc_set_forward): the whole range must lie below 2^48. */
  if ((uint64_t)(uintptr_t)gc_heap.base + bytes > (1ull << 48)) {
    gc_die("the heap's address range is not below 2^48");
  }
  gc_heap.blocks = rec;
  gc_heap.starts = st;
  gc_heap.marks = mk;
  gc_heap.lines = ln;
  gc_heap.pages = pg;
  gc_heap.cards = cd;
  gc_heap.chunks = ch;
  gc_heap.reserved = bytes;
  avant_gc_heap_lo = (uint64_t)(uintptr_t)gc_heap.base;
  avant_gc_heap_len = bytes;
  gc_heap.committed = 0;
  return 1;
}

/* The reservation is AVANT_HEAP_RESERVE_GB GiB (gc_heap.set.reserve_gb;
 * unset, 64, or a quarter of an address-space limit: reserve_mb_first);
 * when the system refuses it (ulimit -v, a container's address-space
 * limit), the size is halved until it succeeds, down to 256 MiB, and a
 * refusal there is a trap. It is the heap's ceiling for the process's life (gc_block_take).
 * Called once, by gc_init_slow. */
/* The smallest reservation tried: 256 MiB, a multiple of the chunk. A
 * smaller heap is still a heap (its ceiling is lower: "heap reservation
 * exhausted" comes sooner), and every part of the collector sizes its
 * tables from the reserved bytes, so any multiple of the chunk is sound. */
#define HEAP_RESERVE_MB_MIN 256ull

/* The default reservation's first size in MiB: 64 GiB, or under an
 * address-space limit (RLIMIT_AS, `ulimit -v`) a quarter of what the limit
 * allows (a multiple of the chunk, at least the minimum), so the rest of
 * the process keeps three quarters: the threads' stacks and the C
 * library's arenas (each thread that allocates in C may reserve one of
 * 64 MiB, and the pool has a thread per CPU) and file mappings. The
 * largest range that fits, which halving from 64 GiB finds, left them
 * so little that a task's thread could not start under a 4 GiB limit.
 * The side tables add about 5% to the range. */
static uint64_t reserve_mb_first(void) {
  struct rlimit rl;
  uint64_t mb = (uint64_t)HEAP_RESERVE_GB_DEFAULT << 10;
  if (getrlimit(RLIMIT_AS, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY) {
    uint64_t q = ((uint64_t)rl.rlim_cur >> 22) & ~(uint64_t)((CHUNK_SIZE >> 20) - 1);
    if (q < HEAP_RESERVE_MB_MIN) {
      q = HEAP_RESERVE_MB_MIN;
    }
    if (mb > q) {
      mb = q;
    }
  }
  return mb;
}

void gc_heap_reserve(void) {
  uint64_t mb;
  if (gc_heap.base) {
    return;
  }
  gc_heap.line_epoch = 1;
  /* 0 when the setting is unset (or a block is taken before gc_init_slow
   * read the settings). */
  mb = gc_heap.set.reserve_gb ? gc_heap.set.reserve_gb << 10 : reserve_mb_first();
  for (;;) {
    if (reserve_all(mb << 20)) {
      return;
    }
    if (mb <= HEAP_RESERVE_MB_MIN) {
      /* A trap (status 1), as a program's own failure is: the system
       * refused even the smallest range, which is the process's
       * environment (an address-space limit, the memory map full), not a
       * fault of the collector. */
      avant_trap_text("cannot reserve the heap's address range: the system refused 256 MiB of address space "
                      "and its side tables (an address-space limit such as `ulimit -v` must allow the program "
                      "at least about 512 MiB)");
    }
    mb = (mb / 2) & ~(uint64_t)((CHUNK_SIZE >> 20) - 1);
    if (mb < HEAP_RESERVE_MB_MIN) {
      mb = HEAP_RESERVE_MB_MIN;
    }
  }
}

static int commit(void *p, uint64_t len) {
  return mprotect(p, (size_t)len, PROT_READ | PROT_WRITE) == 0;
}

/* The collector's stops for the program's environment or its settings
 * (the heap limit, memory the system will not give, the reservation's
 * end): the program ends as a trap does (status 1, its output first,
 * its children stopped, the private directory removed at exit), never
 * by abort(). Never a trap a task's recovery point could take: the
 * thread is inside an allocation or a collection with the heap's state
 * half changed, so the process ends here, and the exit-time verification
 * (AVANT_GC_VERIFY) is skipped, as for an exit inside a collection. The
 * collector's own consistency checks stay gc_die's. */
__attribute__((noreturn, cold, noinline)) void gc_stop(const char *msg) {
  avant_exit_claim();
  gc_thread.nogc = 1;
  fflush(stdout);
  fprintf(stderr, "avant runtime: %s\n", msg);
  avant_stop_children();
  exit(1);
}

/* The heap limit (AVANT_HEAP_MAX_MB) cannot be kept: gc_stop. */
__attribute__((noreturn, cold, noinline)) void gc_heap_limit_stop(void) {
  char msg[200];
  snprintf(msg, sizeof msg, "heap limit: the live heap needs more than AVANT_HEAP_MAX_MB=%llu MiB",
           (unsigned long long)(gc_heap.set.heap_max >> 20));
  gc_stop(msg);
}

/* Every chunk of the reservation is in use: a stop of gc_stop's kind (the
 * range is the process's environment: a quarter of an address-space
 * limit, or AVANT_HEAP_RESERVE_GB). */
static __attribute__((noreturn, cold, noinline)) void reserve_full(void) {
  char msg[320];
  snprintf(msg, sizeof msg,
           "heap reservation exhausted: the heap's address range of %llu MiB is full "
           "(AVANT_HEAP_RESERVE_GB raises it; under an address-space limit such as `ulimit -v` the range is a "
           "quarter of the limit)",
           (unsigned long long)(gc_heap.reserved >> 20));
  gc_stop(msg);
}

/* Commit the next chunk past the high-water mark: its data, its slices
 * of the block records, start bits, mark bits, line marks and page
 * table, and the chunk map's pages holding its entry. Fresh anonymous
 * memory reads as zero, so every side slice is clear. Its block records
 * learn their addresses (fixed for the process's life); the chunk is
 * CHUNK_FREE, clean, for the caller to give a kind. */
static uint64_t commit_new_chunk(void) {
  uint64_t c = gc_heap.committed >> CHUNK_SHIFT;
  uint64_t b0 = c * BLOCKS_PER_CHUNK;
  uint64_t i;
  if (gc_heap.committed + CHUNK_SIZE > gc_heap.reserved) {
    reserve_full();
  }
  {
    uintptr_t e0 = (uintptr_t)&gc_heap.chunks[c] & ~(uintptr_t)4095;
    uintptr_t e1 = ((uintptr_t)&gc_heap.chunks[c + 1] + 4095) & ~(uintptr_t)4095;
    if (!commit((void *)e0, (uint64_t)(e1 - e0)) ||
        !commit(gc_heap.base + gc_heap.committed, CHUNK_SIZE) ||
        !commit(&gc_heap.blocks[b0], BLOCKS_PER_CHUNK * sizeof(Block)) ||
        !commit(&gc_heap.starts[b0 * START_WORDS], CHUNK_START_WORDS * sizeof(uint64_t)) ||
        !commit(&gc_heap.marks[b0 * START_WORDS], CHUNK_START_WORDS * sizeof(uint64_t)) ||
        !commit(&gc_heap.lines[b0 * LINES_PER_BLOCK], BLOCKS_PER_CHUNK * LINES_PER_BLOCK) ||
        !commit(&gc_heap.pages[c * PAGES_PER_CHUNK], PAGES_PER_CHUNK * sizeof(uint32_t)) ||
        !commit(&gc_heap.cards[(uint64_t)c << (CHUNK_SHIFT - CARD_SHIFT)], CHUNK_SIZE >> CARD_SHIFT)) {
      gc_stop("out of memory (a heap chunk could not be committed)");
    }
  }
  for (i = 0; i < BLOCKS_PER_CHUNK; i++) {
    uint64_t k = b0 + i;
    Block *b = &gc_heap.blocks[k];
    b->base = gc_heap.base + (k << BLOCK_SHIFT);
    b->line_mark = &gc_heap.lines[k * LINES_PER_BLOCK];
    b->start = &gc_heap.starts[k * START_WORDS];
    b->in_use = 0;
  }
  memset(&gc_heap.chunks[c], 0, sizeof(GcChunk));
  gc_heap.chunks[c].kind = CHUNK_FREE;
  /* Release order: the chunk's slices above are committed before
   * another thread can read the new bound (gc_committed). */
  __atomic_store_n(&gc_heap.committed, gc_heap.committed + CHUNK_SIZE, __ATOMIC_RELEASE);
  return c;
}

/* The free chunk K below the high-water mark leaves the free chunks for
 * its taker (gc_chunk_take, gc_chunk_take_at). */
static void take_free_chunk(uint64_t k) {
  uint64_t b;
  gc_heap.free_chunks--;
  /* A taken chunk is in neither count until its taker gives it a
   * kind (gc_chunk_account's comment). */
  gc_chunk_account(k, -1);
  /* A decommitted chunk's data is read-write again (zero); its
   * side slices were madvised (zero) and its records keep their
   * addresses. A reused chunk's mark bits may be stale: a full
   * collection clears only the chunks in use when it starts. */
  if (gc_heap.chunks[k].decommitted) {
    if (!commit(chunk_base(k), CHUNK_SIZE)) {
      gc_stop("out of memory (a heap chunk could not be committed)");
    }
    gc_heap.chunks[k].decommitted = 0;
  } else {
    memset(&gc_heap.marks[k * CHUNK_START_WORDS], 0, CHUNK_START_WORDS * sizeof(uint64_t));
  }
  for (b = k * BLOCKS_PER_CHUNK; b < (k + 1) * BLOCKS_PER_CHUNK; b++) {
    gc_heap.blocks[b].in_use = 0;
    gc_heap.blocks[b].clean = 0;
  }
}

/* The N chunks from FIRST exactly, when each is free or past the
 * high-water mark (committed then), for a huge run that grows in place
 * (avant_gc_large_extend); 0 and nothing taken otherwise. */
int gc_chunk_take_at(uint64_t first, uint64_t n) {
  uint64_t hw = gc_heap.committed >> CHUNK_SHIFT;
  uint64_t k;
  if (first > hw || (first + n) * (uint64_t)CHUNK_SIZE > gc_heap.reserved) {
    return 0;
  }
  for (k = first; k < first + n && k < hw; k++) {
    if (gc_heap.chunks[k].kind != CHUNK_FREE) {
      return 0;
    }
  }
  for (k = first; k < first + n; k++) {
    if (k < hw) {
      take_free_chunk(k);
    } else {
      commit_new_chunk();
    }
  }
  return 1;
}

/* N contiguous chunks for the caller to give a kind (CHUNK_SMALL, a
 * large-object chunk, or a huge object's run): the first run of N free
 * chunks below the high-water mark, else N new chunks past it. Their
 * GcChunk entries keep only `dirty`. Never fails: past the reservation
 * the program ends (reserve_full). */
uint64_t gc_chunk_take(uint64_t n) {
  uint64_t hw;
  uint64_t c;
  uint64_t run = 0;
  if (!gc_heap.base) {
    gc_heap_reserve();
  }
  hw = gc_heap.committed >> CHUNK_SHIFT;
#ifdef AVANT_GC_TUNE
  if (gc_tune.trace && n > 1) {
    /* The chunk map at a huge object's take: S small, L large-object, H
     * huge, F free resident, f free not resident. */
    char m[512];
    uint64_t i, j = 0;
    for (i = 0; i < hw && j < sizeof m - 1; i++) {
      const GcChunk *ch = &gc_heap.chunks[i];
      m[j++] = ch->kind == CHUNK_FREE ? (ch->dirty && !ch->decommitted ? 'F' : 'f')
               : ch->kind == CHUNK_SMALL ? 'S' : ch->kind == CHUNK_LARGE ? 'L' : 'H';
    }
    m[j] = 0;
    fprintf(stderr, "avant gc trace: take %llu chunks: %s\n", (unsigned long long)n, m);
  }
#endif
  if (gc_heap.free_chunks >= n) {
    for (c = 0; c < hw; c++) {
      if (gc_heap.chunks[c].kind != CHUNK_FREE) {
        run = 0;
        continue;
      }
      if (++run == n) {
        uint64_t first = c + 1 - n;
        uint64_t k;
        for (k = first; k <= c; k++) {
          take_free_chunk(k);
        }
        return first;
      }
    }
  }
  c = commit_new_chunk();
  for (run = 1; run < n; run++) {
    commit_new_chunk();
  }
  return c;
}

/* Chunk C's share of the two counts gc_heap_return starts from, added (SIGN 1)
 * or taken back (SIGN -1):
 * gc_heap.free_resident_other holds its resident free bytes other than a
 * small chunk's free blocks, which are gc_heap.free_resident's (the dirty
 * free pages of a large-object chunk, a free chunk's whole data while it
 * is dirty and committed), and gc_heap.clean_empty_chunks counts it when
 * it is empty, not decommitted and holds no resident free byte (a small or
 * large-object chunk with nothing in use and nothing resident, a free
 * chunk that is committed and clean): the chunks gc_heap_return's first
 * loop decommits whatever the total is. Called around the changes of a
 * chunk's kind (a chunk gc_chunk_take hands out is in neither count until
 * its taker has given it its kind and adds it); the changes inside a kind
 * are counted where they happen (gc_block_take; take_run, give_run and
 * trim_run of avant_gc_los.c; the madvises of gc_heap_return).
 * AVANT_GC_VERIFY recounts both at every gc_heap_return and stops the
 * program on a difference. */
void gc_chunk_account(uint64_t c, int sign) {
  const GcChunk *ch = &gc_heap.chunks[c];
  uint64_t res = 0;
  int clean = 0;
  if (ch->kind == CHUNK_SMALL) {
    clean = ch->used == 0 && ch->nres == 0;
  } else if (ch->kind == CHUNK_LARGE) {
    uint32_t w;
    for (w = 0; w < PAGE_WORDS; w++) {
      res += (uint64_t)__builtin_popcountll(ch->dirty_pages[w] & ~ch->alloc[w]) * PAGE_SIZE;
    }
    clean = ch->used == 0 && res == 0;
  } else if (ch->kind == CHUNK_FREE && !ch->decommitted) {
    res = ch->dirty ? CHUNK_SIZE : 0;
    clean = res == 0;
  }
  if (sign > 0) {
    gc_heap.clean_empty_chunks += (uint32_t)clean;
    gc_heap.free_resident_other += res;
  } else {
    gc_heap.clean_empty_chunks -= (uint32_t)clean;
    gc_heap.free_resident_other -= res;
  }
}

/* Chunk C back to CHUNK_FREE (its data stays committed; dirty unless
 * the caller returned its pages). */
void gc_chunk_give(uint64_t c) {
  uint8_t was = gc_heap.chunks[c].kind;
  gc_heap.small_take = NULL;
  gc_chunk_account(c, -1);
  memset(&gc_heap.chunks[c], 0, sizeof(GcChunk));
  gc_heap.chunks[c].kind = CHUNK_FREE;
  gc_heap.chunks[c].dirty = was != CHUNK_FREE;
  gc_heap.chunks[c].idle = (uint32_t)gc_heap.return_clock;
  gc_heap.free_chunks++;
  gc_chunk_account(c, 1);
}

/* Give the pages of [P, P + LEN) back to the OS (page-aligned): they stay
 * mapped read-write and read as zero when touched again. */
void gc_return_pages(void *p, size_t len) {
  if (len) {
    madvise(p, len, MADV_DONTNEED);
  }
}

/* A chunk of small-object blocks: every block on its own free list,
 * lowest address on top. */
static uint64_t make_small_chunk(void) {
  uint64_t c = gc_chunk_take(1);
  uint64_t b0 = c * BLOCKS_PER_CHUNK;
  GcChunk *ch = &gc_heap.chunks[c];
  int dirty = ch->dirty;
  int i;
  ch->kind = CHUNK_SMALL;
  ch->dirty = 0;
  ch->used = 0;
  ch->free = NULL;
  ch->nfree = BLOCKS_PER_CHUNK;
  ch->nres = dirty ? (uint8_t)BLOCKS_PER_CHUNK : 0;
  for (i = (int)BLOCKS_PER_CHUNK - 1; i >= 0; i--) {
    Block *b = &gc_heap.blocks[b0 + (uint64_t)i];
    b->in_use = 0;
    b->clean = dirty ? 0 : 1;
    b->next = ch->free;
    ch->free = b;
  }
  if (dirty) {
    gc_heap.free_resident += CHUNK_SIZE;
  }
  gc_chunk_account(c, 1);
  if (c < gc_heap.small_hint) {
    gc_heap.small_hint = c;
  }
  return c;
}

/* The chunk the next block is taken from when the last one's cannot be
 * used again (gc_heap.small_take's comment): the lowest small chunk with
 * a free block, or a new one. Here, once per chunk taken from and not
 * once per block (gc_block_take used to test it at every clean block), a chunk
 * that is empty
 * with nothing resident (a new one, or one whose free blocks were all
 * given back to the OS) leaves gc_heap.clean_empty_chunks: its first
 * block is about to be taken. */
static __attribute__((noinline)) GcChunk *block_take_chunk(void) {
  GcChunk *ch = NULL;
  uint64_t hw;
  uint64_t c;
  if (!gc_heap.base) {
    gc_heap_reserve();
  }
  hw = gc_heap.committed >> CHUNK_SHIFT;
  for (c = gc_heap.small_hint; c < hw; c++) {
    if (gc_heap.chunks[c].kind == CHUNK_SMALL && gc_heap.chunks[c].nfree) {
      ch = &gc_heap.chunks[c];
      break;
    }
  }
  if (!ch) {
    c = make_small_chunk();
    ch = &gc_heap.chunks[c];
  }
  gc_heap.small_hint = c;
  if (ch->used == 0 && ch->nres == 0) {
    gc_heap.clean_empty_chunks--;
  }
  gc_heap.small_take = ch;
  return ch;
}

/* A free block, its start bits and line marks clear, not yet in use
 * (gc_new_block makes it so): from the lowest small chunk that has one
 * (the chunk the last block came from while that still holds,
 * gc_heap.small_take; block_take_chunk otherwise). Never fails: past the
 * reservation the program ends (reserve_full). Memory is not charged
 * here; gc_heap.heap_bytes is gc_new_block's. */
Block *gc_block_take(void) {
  Block *b;
  GcChunk *ch = gc_heap.small_take;
  if (__builtin_expect(!ch || !ch->nfree, 0)) {
    ch = block_take_chunk();
  }
  b = ch->free;
  ch->free = b->next;
  ch->nfree--;
  ch->used++;
  b->next = NULL;
  if (!b->clean) {
    gc_heap.free_resident -= BLOCK_SIZE;
    ch->nres--;
  }
  b->clean = 0;
  memset(b->line_mark, 0, LINES_PER_BLOCK);
  memset(b->start, 0, START_WORDS * sizeof(uint64_t));
  return b;
}

/* Back to its chunk's free list (the block must already be out of use).
 * Its memory stays resident until gc_heap_return. */
void gc_block_give(Block *b) {
  uint64_t c = (uint64_t)(b->base - gc_heap.base) >> CHUNK_SHIFT;
  GcChunk *ch = &gc_heap.chunks[c];
  b->in_use = 0;
  b->clean = 0;
  b->idle = gc_heap.return_clock;
  ch->used--;
  if (ch->used == 0) {
    ch->idle = (uint32_t)gc_heap.return_clock;
  }
  b->next = ch->free;
  ch->free = b;
  ch->nfree++;
  ch->nres++;
  gc_heap.free_resident += BLOCK_SIZE;
  if (c < gc_heap.small_hint) {
    gc_heap.small_hint = c;
    gc_heap.small_take = NULL;
  }
}

/* Decommit chunk C, wholly free: its data returned and made PROT_NONE
 * (no commit charge), its side slices returned (they read as zero), and
 * it is CHUNK_FREE. Its block records stay (they hold only addresses). */
static void decommit_chunk(uint64_t c) {
  uint64_t b0 = c * BLOCKS_PER_CHUNK;
  uint8_t kind = gc_heap.chunks[c].kind;
  if (kind == CHUNK_LARGE) {
    gc_large_chunk_gone(c);
  }
  if (kind != CHUNK_FREE) {
    gc_chunk_give(c);
  }
  /* A free chunk, committed: it leaves both counts (decommitted, it is in
   * neither). */
  gc_chunk_account(c, -1);
  gc_return_pages(chunk_base(c), CHUNK_SIZE);
  mprotect(chunk_base(c), CHUNK_SIZE, PROT_NONE);
  gc_return_pages(&gc_heap.starts[b0 * START_WORDS], CHUNK_START_WORDS * sizeof(uint64_t));
  gc_return_pages(&gc_heap.marks[b0 * START_WORDS], CHUNK_START_WORDS * sizeof(uint64_t));
  gc_return_pages(&gc_heap.lines[b0 * LINES_PER_BLOCK], BLOCKS_PER_CHUNK * LINES_PER_BLOCK);
  gc_return_pages(&gc_heap.pages[c * PAGES_PER_CHUNK], PAGES_PER_CHUNK * sizeof(uint32_t));
  gc_return_pages(&gc_heap.cards[(uint64_t)c << (CHUNK_SHIFT - CARD_SHIFT)], CHUNK_SIZE >> CARD_SHIFT);
  gc_heap.chunks[c].dirty = 0;
  gc_heap.chunks[c].decommitted = 1;
}

/* The resident free bytes of chunk C: free blocks not madvised (counted
 * in GcChunk.nres as blocks join and leave the free list and are
 * madvised; once a walk of the free list at every call, which a young
 * collection that emptied a block makes; AVANT_GC_VERIFY still walks it
 * and stops on a count that differs), the
 * dirty free pages of a large-object chunk, or a free chunk's whole data
 * while it is dirty. */
static uint64_t chunk_resident_free(uint64_t c) {
  GcChunk *ch = &gc_heap.chunks[c];
  uint64_t n = 0;
  if (ch->kind == CHUNK_SMALL) {
    n = (uint64_t)ch->nres * BLOCK_SIZE;
    if (gc_heap.set.verify) {
      uint64_t w = 0;
      Block *b;
      for (b = ch->free; b; b = b->next) {
        if (!b->clean) {
          w += BLOCK_SIZE;
        }
      }
      if (w != n) {
        gc_die("avant gc verify: a chunk's count of resident free blocks differs from its free list");
      }
    }
  } else if (ch->kind == CHUNK_LARGE) {
    uint32_t w;
    for (w = 0; w < PAGE_WORDS; w++) {
      n += (uint64_t)__builtin_popcountll(ch->dirty_pages[w] & ~ch->alloc[w]) * PAGE_SIZE;
    }
  } else if (ch->kind == CHUNK_FREE && !ch->decommitted && ch->dirty) {
    n = CHUNK_SIZE;
  }
  return n;
}

/* Returning memory after a full collection.
 * Two rules keep a cycle from returning what the next one
 * takes back. Only idle memory goes back: memory freed before this full
 * collection began and not reused since (a block's, a chunk's idle
 * stamp below the current count of full collections), so a buffer freed
 * and reallocated every cycle (a parse pool, a sort's scratch) stays
 * resident. And free memory up to the retention target, the largest of
 * 4 MiB, a quarter of the live bytes and the most memory one of the last
 * RETAIN_CYCLES full collections' cycles used beyond its live bytes
 * (GcHeap.cycle_peak: a program that allocates and frees large storage
 * in cycles keeps what a cycle takes, as mimalloc keeps freed pages and
 * Go's scavenger keeps the heap goal; before, Compress::LZWDecode gave
 * back and faulted in again about 3 MB a cycle), stays resident. The rest goes
 * back, highest chunks first: a wholly free or empty chunk is
 * decommitted (madvised, made PROT_NONE, its side slices madvised; one
 * whose memory is already returned always is: keeping it costs only
 * commit charge), then free blocks are madvised one by one, then the
 * dirty free pages of large-object chunks.
 *
 * Nothing to do is found at once: the
 * resident free bytes are a total kept as they change (gc_heap.free_resident
 * and free_resident_other), and the chunks the first loop decommits
 * whatever the total is (empty, committed, nothing resident) are counted
 * (gc_heap.clean_empty_chunks, gc_chunk_account). With the total within
 * the target the first loop decommits only those chunks and the second
 * does nothing, so a call that finds the total within the target and no
 * such chunk returns without reading the chunk map. It used to be that every
 * call summed every chunk's resident free bytes and looked at every chunk
 * (a young collection that empties a block calls this: 172 instructions
 * at four chunks, sixteen popcounts for each large-object chunk, growing
 * with the heap). AVANT_GC_VERIFY recounts both from the chunk map, as
 * every call did. */
/* After an explicit full collection: what the collection itself freed is idle
 * too (the clock moves on), and no retention history keeps it. */
void gc_heap_return_all(void) {
  uint64_t hist[RETAIN_CYCLES];
  uint32_t k;
  uint64_t yk = gc_heap.young_keep;
  for (k = 0; k < RETAIN_CYCLES; k++) {
    hist[k] = gc_heap.retain_hist[k];
    gc_heap.retain_hist[k] = 0;
  }
  gc_heap.young_keep = 0;
  gc_heap.return_clock++;
  gc_heap_return(gc_heap.live);
  for (k = 0; k < RETAIN_CYCLES; k++) {
    gc_heap.retain_hist[k] = hist[k];
  }
  gc_heap.young_keep = yk;
}

void gc_heap_return(uint64_t live) {
  uint64_t keep = live / 4 > (4ull << 20) ? live / 4 : (4ull << 20);
  uint32_t k;
  for (k = 0; k < RETAIN_CYCLES; k++) {
    if (gc_heap.retain_hist[k] > keep) {
      keep = gc_heap.retain_hist[k];
    }
  }
  /* What the young cycles used beyond the heap (YOUNG_RETAIN): a
   * program that runs no full collection never writes retain_hist. */
  if (TUNE(retain_young, 1) && gc_heap.young_keep > keep) {
    keep = gc_heap.young_keep;
  }
  uint64_t hw = gc_heap.committed >> CHUNK_SHIFT;
  uint64_t now = gc_heap.return_clock;
  uint64_t total = gc_heap.free_resident + gc_heap.free_resident_other;
  uint64_t c;
  if (!hw) {
    return;
  }
  if (gc_heap.set.verify) {
    uint64_t t = 0;
    uint32_t e = 0;
    for (c = 0; c < hw; c++) {
      const GcChunk *ch = &gc_heap.chunks[c];
      uint64_t r = chunk_resident_free(c);
      t += r;
      e += (uint32_t)(r == 0 && (((ch->kind == CHUNK_SMALL || ch->kind == CHUNK_LARGE) && ch->used == 0) ||
                                 (ch->kind == CHUNK_FREE && !ch->decommitted)));
    }
    if (t != total) {
      gc_die("avant gc verify: the total of the resident free bytes differs from the chunk map's");
    }
    if (e != gc_heap.clean_empty_chunks) {
      gc_die("avant gc verify: the count of the empty chunks with nothing resident differs from the chunk map's");
    }
  }
#ifdef AVANT_GC_TUNE
  if (gc_tune.trace) {
    fprintf(stderr, "avant gc trace: return total=%llu keep=%llu clean_empty=%u\n", (unsigned long long)total,
            (unsigned long long)keep, gc_heap.clean_empty_chunks);
  }
#endif
  if (total <= keep && gc_heap.clean_empty_chunks == 0) {
    return;
  }
  /* What follows may leave the chunk blocks are being taken from empty
   * with nothing resident, or decommit it: the next take looks again. */
  gc_heap.small_take = NULL;
  for (c = hw; c-- > 0;) {
    GcChunk *ch = &gc_heap.chunks[c];
    int empty = ((ch->kind == CHUNK_SMALL || ch->kind == CHUNK_LARGE) && ch->used == 0) ||
                (ch->kind == CHUNK_FREE && !ch->decommitted);
    uint64_t r;
    if (!empty || ch->idle >= now) {
      continue;
    }
    r = chunk_resident_free(c);
    /* A chunk goes only when what stays resident is still the target:
     * decommitted on the total alone, a cycle 37 KB over its target gave
     * back a 3.2 MB chunk and faulted it in again (Compress::LZWDecode at
     * the 1 MiB young start: 273,211 page faults, 1.77 s against 0.81). */
#ifdef AVANT_GC_TUNE
    if (r == 0 || (gc_tune.ret ? total - r >= keep : total > keep)) {
#else
    if (r == 0 || total - r >= keep) {
#endif
      if (ch->kind == CHUNK_SMALL) {
        gc_heap.free_resident -= r;
      }
      total -= r;
      decommit_chunk(c);
    }
  }
  /* First the large-object pages free for LARGE_RETURN_AGE ticks, in any
   * chunk (a busy chunk's long-free pages too). */
  for (c = hw; TUNE(ret_age, LARGE_RETURN_AGE) && c-- > 0 && total > keep;) {
    GcChunk *ch = &gc_heap.chunks[c];
    uint32_t p = 0;
    uint64_t before = total;
    if (ch->kind != CHUNK_LARGE) {
      continue;
    }
    while (p < PAGES_PER_CHUNK && total > keep) {
      uint32_t q = p;
      /* One madvise per run of such pages. */
      while (q < PAGES_PER_CHUNK && total > keep &&
             ((ch->dirty_pages[q >> 6] & ~ch->alloc[q >> 6]) >> (q & 63) & 1ULL) &&
             (uint8_t)((uint8_t)now - ch->freed_at[q]) >= TUNE(ret_age, LARGE_RETURN_AGE)) {
        ch->dirty_pages[q >> 6] &= ~(1ULL << (q & 63));
        gc_heap.free_resident_other -= PAGE_SIZE;
        total -= PAGE_SIZE;
        q++;
      }
      if (q > p) {
        gc_return_pages(chunk_base(c) + ((size_t)p << PAGE_SHIFT), (size_t)(q - p) << PAGE_SHIFT);
        p = q;
      } else {
        p++;
      }
    }
    /* An empty chunk's last dirty pages: the next call decommits it. */
    if (total != before && ch->used == 0 && chunk_resident_free(c) == 0) {
      gc_heap.clean_empty_chunks++;
    }
  }
  for (c = hw; c-- > 0 && total > keep;) {
    GcChunk *ch = &gc_heap.chunks[c];
    if (ch->kind == CHUNK_SMALL) {
      Block *b;
      for (b = ch->free; b && total > keep; b = b->next) {
        if (!b->clean && b->idle < now) {
          gc_return_pages(b->base, BLOCK_SIZE);
          b->clean = 1;
          ch->nres--;
          gc_heap.free_resident -= BLOCK_SIZE;
          total -= BLOCK_SIZE;
          /* An empty chunk's last resident block: the next call
           * decommits the chunk. */
          if (ch->used == 0 && ch->nres == 0) {
            gc_heap.clean_empty_chunks++;
          }
        }
      }
    } else if (ch->kind == CHUNK_LARGE && ch->idle < now) {
      uint32_t p = 0;
      uint64_t before = total;
      while (p < PAGES_PER_CHUNK && total > keep) {
        uint32_t q = p;
        /* One madvise per run of dirty free pages. */
        while (q < PAGES_PER_CHUNK && total > keep &&
               ((ch->dirty_pages[q >> 6] & ~ch->alloc[q >> 6]) >> (q & 63) & 1ULL)) {
          ch->dirty_pages[q >> 6] &= ~(1ULL << (q & 63));
          gc_heap.free_resident_other -= PAGE_SIZE;
          total -= PAGE_SIZE;
          q++;
        }
        if (q > p) {
          gc_return_pages(chunk_base(c) + ((size_t)p << PAGE_SHIFT), (size_t)(q - p) << PAGE_SHIFT);
          p = q;
        } else {
          p++;
        }
      }
      /* An empty chunk's last dirty pages: the next call decommits it. */
      if (total != before && ch->used == 0 && chunk_resident_free(c) == 0) {
        gc_heap.clean_empty_chunks++;
      }
    }
  }
}

/* The mature space's blocks in order in its list alone (GcSpace's
 * comment): back is emptied into list and
 * rev cleared, the order unchanged. For the code that walks the blocks in
 * order through Block.next: a full collection (its sweep, its
 * defragmentation, the young allocator's list rebuilt after it) and
 * mature allocation looking for a hole (place). O(the space's blocks)
 * when there is something to do, nothing otherwise. */
void gc_mature_normalize(void) {
  GcSpace *sp = &gc_heap.space[SPACE_MATURE];
  Block *head = sp->rev ? sp->back : sp->list;
  Block *tail = sp->rev ? sp->list : sp->back;
  Block *r = NULL;
  if (!sp->rev && !sp->back) {
    return;
  }
  /* The order is HEAD from its top down, then TAIL from its bottom up:
   * TAIL reversed, appended to HEAD. */
  while (tail) {
    Block *n = tail->next;
    tail->next = r;
    r = tail;
    tail = n;
  }
  if (!head) {
    head = r;
  } else {
    Block *t = head;
    while (t->next) {
      t = t->next;
    }
    t->next = r;
  }
  sp->list = head;
  sp->back = NULL;
  sp->rev = 0;
}

/* The live lines of B, eight line marks at a time against the epoch
 * (the young sweep's word-wise reading;
 * before, a byte loop over the 128 marks). */
int gc_block_live_lines(Block *b) {
  uint64_t epoch8 = line_epoch8();
  uint64_t sum = 0;
  int k;
  /* Each word's live bytes as 0 or 1 per byte, added byte-wise (sixteen
   * words: no byte passes 16), and the bytes summed once at the end (one
   * multiply a block, not one a word). */
  for (k = 0; k < LINE_WORDS; k++) {
    uint64_t m;
    memcpy(&m, b->line_mark + 8 * k, sizeof m);
    sum += live_bytes_mask(m, epoch8) >> 7;
  }
  return (int)((sum * 0x0101010101010101ULL) >> 56);
}

/* Whether B has a live line (the young collection's first question of
 * every young block; it used to count them). */
int gc_block_any_live(const Block *b) {
  uint64_t epoch8 = line_epoch8();
  int k;
  for (k = 0; k < LINE_WORDS; k++) {
    uint64_t m;
    memcpy(&m, b->line_mark + 8 * k, sizeof m);
    if (live_bytes_mask(m, epoch8)) {
      return 1;
    }
  }
  return 0;
}

/* The line sweep of block B over the lines LO..HI (moved here from
 * avant_gc_sticky.c so the full sweep,
 * gc_keep_if_live, shares it with the young sweep): a line no survivor
 * marked at the current epoch is free, and its start bits are cleared.
 * Word-wise: the block's 128 line marks are read 8
 * at a time and compared with the epoch replicated into every byte; one
 * pass frees the young range's dead lines (their start bits cleared, two
 * lines per start word), counts the block's live lines and finds its
 * first hole, which the byte-wise sweep, gc_block_live_lines and
 * gc_reset_block_bump's find_hole did in three passes. Returns the live
 * line count and leaves the block's bump and limit on its first hole (as
 * gc_reset_block_bump does: search 0; a full block's cursor at its end).
 * *FREED counts the freed lines of the range. A block with no live line
 * is left as it is: its whole range is
 * counted freed and 0 returned; the caller frees such a block (the young
 * sweep; the full sweep does not come here with one), and a block taken
 * again has its start bits, line marks and cursor set anew
 * (gc_block_take, gc_new_block), so clearing them here was work nothing
 * read. */
int gc_sweep_block_lines(Block *b, int lo, int hi, uint64_t *freed) {
  uint64_t epoch8 = line_epoch8();
  uint64_t live_bits[LINE_WORDS];
  uint64_t range_lo = (uint64_t)lo;
  uint64_t range_hi = (uint64_t)hi;
  uint64_t sum = 0;
  int live;
  int k;
  int first_free = -1;
  int hole_end = LINES_PER_BLOCK;
  for (k = 0; k < LINE_WORDS; k++) {
    uint64_t m;
    memcpy(&m, b->line_mark + 8 * k, sizeof m);
    live_bits[k] = live_bytes_mask(m, epoch8);
    sum += live_bits[k] >> 7;
  }
  live = (int)((sum * 0x0101010101010101ULL) >> 56);
  if (live == 0) {
    int a = lo < 0 ? 0 : lo;
    int z = hi > LINES_PER_BLOCK ? LINES_PER_BLOCK : hi;
    if (z > a) {
      *freed += (uint64_t)(z - a);
    }
    return 0;
  }
  for (k = 0; k < LINE_WORDS; k++) {
    uint64_t freeb = ~live_bits[k] & 0x8080808080808080ULL;
    int base = 8 * k;
    if (first_free < 0 && freeb) {
      first_free = base + (__builtin_ctzll(freeb) >> 3);
    }
    /* The young range's free lines in this group: clear their start bits
     * (lines 2j and 2j + 1 share start word j: the low and high half). */
    if (freeb == 0x8080808080808080ULL && (uint64_t)base >= range_lo && (uint64_t)base + 8 <= range_hi) {
      /* The whole group is free and young: four start words. */
      b->start[base >> 1] = 0;
      b->start[(base >> 1) + 1] = 0;
      b->start[(base >> 1) + 2] = 0;
      b->start[(base >> 1) + 3] = 0;
      *freed += 8;
    } else if ((uint64_t)base + 8 > range_lo && (uint64_t)base < range_hi && freeb) {
      int j;
      for (j = 0; j < 4; j++) {
        uint64_t pair = (freeb >> (16 * j)) & 0x8080ULL;
        int l0 = base + 2 * j;
        uint64_t clear = 0;
        if ((pair & 0x80ULL) && (uint64_t)l0 >= range_lo && (uint64_t)l0 < range_hi) {
          clear |= 0xffffffffULL;
          (*freed)++;
        }
        if ((pair & 0x8000ULL) && (uint64_t)(l0 + 1) >= range_lo && (uint64_t)(l0 + 1) < range_hi) {
          clear |= 0xffffffff00000000ULL;
          (*freed)++;
        }
        b->start[l0 >> 1] &= ~clear;
      }
    }
  }
  if (first_free >= 0) {
    /* The hole ends at the first live line after it. */
    int l = first_free + 1;
    while (l < LINES_PER_BLOCK) {
      int kk = l >> 3;
      uint64_t lb = live_bits[kk] >> (8 * (l & 7));
      if (lb) {
        hole_end = l + (__builtin_ctzll(lb) >> 3);
        break;
      }
      l = (kk + 1) * 8;
    }
    b->bump = b->base + (size_t)first_free * LINE_SIZE;
    b->limit = b->base + (size_t)hole_end * LINE_SIZE;
  } else {
    b->bump = b->base + BLOCK_SIZE;
    b->limit = b->base + BLOCK_SIZE;
  }
  b->search = first_free >= 0 ? 0 : LINES_PER_BLOCK;
  return live;
}


size_t gc_obj_total(const AvantHeader *h) {
  return align_up(sizeof(AvantHeader) + (size_t)h->size);
}

/* p is a heap payload iff it is 8-aligned and its
 * header is the start of a live object: in the committed range (one
 * compare; static objects such as string literals fail it at once),
 * its granule's start bit set, and its chunk a small-object chunk whose
 * block is in use, or a large-object chunk (a large object's header has
 * its start bit too; it is set exactly while the object lives). OL
 * receives a large object's header, OB a block object's block. */
/* No start bit at granule G (offset OFF): an object the inline path
 * allocated has none until something needs it (late start bits,
 * avant_gc_alloc.c): its block's are set now,
 * and the bit is read again. Out of line and cold: the lookup itself
 * stays as small as it was (with this code in its body every lookup
 * cost more: about 0.8 M instructions on scenario 8 of the collector
 * benchmark when it was measured). */
static __attribute__((noinline, cold)) int late_start(uintptr_t off, uint64_t g) {
  if (gc_heap.chunks[off >> CHUNK_SHIFT].kind != CHUNK_SMALL || !gc_heap.blocks[off >> BLOCK_SHIFT].in_use) {
    return 0;
  }
  gc_lazy_touch(&gc_heap.blocks[off >> BLOCK_SHIFT]);
  return (int)((start_word(&gc_heap.starts[g >> 6]) >> (g & 63)) & 1ULL);
}

int gc_is_heap_payload(void *p, Block **ob, AvantHeader **ol) {
  uintptr_t off;
  uint64_t g;
  uint8_t kind;
  if (!p || (uintptr_t)p % ALIGN) {
    return 0;
  }
  /* The header's offset in integers: P may be any word a root holds (a
   * root slot of a Ptr names whatever C put there, such as the small
   * handle std.regex keeps for a DFA scanner), and a pointer moved
   * below a small address is undefined in C. */
  off = (uintptr_t)p - sizeof(AvantHeader) - (uintptr_t)gc_heap.base;
  if (off >= gc_committed()) {
    return 0;
  }
  g = off >> 3;
  if (!((start_word(&gc_heap.starts[g >> 6]) >> (g & 63)) & 1ULL) && !late_start(off, g)) {
    return 0;
  }
  kind = gc_heap.chunks[off >> CHUNK_SHIFT].kind;
  if (kind == CHUNK_SMALL) {
    Block *b = &gc_heap.blocks[off >> BLOCK_SHIFT];
    if (!b->in_use) {
      return 0;
    }
    if (ob) {
      *ob = b;
    }
    if (ol) {
      *ol = NULL;
    }
    return 1;
  }
  if (kind == CHUNK_LARGE || kind == CHUNK_HUGE) {
    if (ob) {
      *ob = NULL;
    }
    if (ol) {
      *ol = avant_header(p);
    }
    return 1;
  }
  return 0;
}

/* The large object whose page run holds byte offset OFF of the heap, or
 * NULL: in a large-object chunk the page table names the run's first
 * page (one read); in a huge run the object starts
 * its head chunk. The header is 8 bytes into the run's first page. */
static AvantHeader *large_holding(uintptr_t off) {
  uint64_t c = off >> CHUNK_SHIFT;
  const GcChunk *ch = &gc_heap.chunks[c];
  uint8_t *hs;
  if (ch->kind == CHUNK_LARGE) {
    uint32_t v = gc_heap.pages[off >> PAGE_SHIFT];
    if (!v) {
      return NULL;
    }
    hs = chunk_base(c) + ((size_t)(v - 1) << PAGE_SHIFT) + 8;
  } else if (ch->kind == CHUNK_HUGE) {
    hs = chunk_base(c) + 8;
  } else if (ch->kind == CHUNK_HUGE_CONT) {
    hs = chunk_base(ch->head) + 8;
  } else {
    return NULL;
  }
  if (!start_bit_at_mt(hs)) {
    return NULL;
  }
  return (AvantHeader *)hs;
}

/*
 * Object start, or the payload of the object that contains p.
 * An interior slot (a field's or element's address) can be rooted;
 * the young copy must still move the object and keep the same offset
 * into it. In a block: the nearest start bit at or before p, a 64-bit
 * word of the start bitmap at a time, bounded by the block (an object
 * never spans two blocks), and p must lie inside that object. In a
 * large-object chunk or a huge run: large_holding.
 */
void *gc_object_payload(void *p, Block **ob, AvantHeader **ol) {
  uintptr_t off;
  if (gc_is_heap_payload(p, ob, ol)) {
    return p;
  }
  if (!p || !heap_offset_mt(p, &off)) {
    return NULL;
  }
  if (gc_heap.chunks[off >> CHUNK_SHIFT].kind == CHUNK_SMALL) {
    Block *b = &gc_heap.blocks[off >> BLOCK_SHIFT];
    uint8_t *addr = (uint8_t *)p;
    size_t g;
    size_t w;
    uint64_t bits;
    if (!b->in_use) {
      return NULL;
    }
    /* The block's late start bits: an address inside an object the
     * inline path allocated is found by them like any other. */
    gc_lazy_touch(b);
    g = (size_t)((off & (BLOCK_SIZE - 1)) >> 3);
    w = g >> 6;
    bits = start_word(&b->start[w]) & (~0ULL >> (63 - (g & 63)));
    while (!bits) {
      if (w == 0) {
        return NULL;
      }
      bits = start_word(&b->start[--w]);
    }
    {
      size_t cand = (w * 64 + (size_t)(63 - __builtin_clzll(bits))) * 8;
      AvantHeader *h = (AvantHeader *)(b->base + cand);
      uint8_t *hs = (uint8_t *)h;
      if (addr >= hs && addr < hs + gc_obj_total_any(h)) {
        if (ob) {
          *ob = b;
        }
        if (ol) {
          *ol = NULL;
        }
        return payload_of(h);
      }
    }
    return NULL;
  }
  {
    AvantHeader *h = large_holding(off);
    uint8_t *addr = (uint8_t *)p;
    if (h && addr >= (uint8_t *)h && addr < (uint8_t *)h + gc_obj_total(h)) {
      if (ob) {
        *ob = NULL;
      }
      if (ol) {
        *ol = h;
      }
      return payload_of(h);
    }
  }
  return NULL;
}

int avant_is_heap(void *payload) {
  return gc_is_heap_payload(payload, NULL, NULL);
}

/* The heap's reservation as generated code reads it (avant_rt.h): its
 * first byte and its size, set once by
 * gc_heap_reserve and zero before it. */
uint64_t avant_gc_heap_lo;
uint64_t avant_gc_heap_len;

/* The contract (ABI name kept): 1 when a young
 * collection can move this object, 0 when no collection before the next
 * full one moves it; .parallel keeps a raw address only on 0. Under S+
 *  a young block object may be copied, so it is 1 for one
 * that is not pinned; mature and large objects stay put, so a parallel
 * numeric loop can keep their address. (Under candidate S alone, a
 * build since deleted, no young collection moved anything and it was 0
 * for every object; under E, deleted too, it was 1 for every young block
 * object.) */
int32_t avant_is_young(void *payload) {
  AvantHeader *h;
  uint16_t fl;
  if (!payload || ((uintptr_t)payload & (ALIGN - 1)) != 0) {
    return 0;
  }
  h = avant_header(payload);
  fl = avant_hdr_flags(h);
  /* A large or pinned object never moves, even when it is still in the young set. */
  if ((fl & (AVANT_FLAG_LARGE | AVANT_FLAG_PINNED)) || gc_is_local_pinned(payload)) {
    return 0;
  }
  if ((fl & (AVANT_FLAG_YOUNG | AVANT_FLAG_HEAP)) ==
      (AVANT_FLAG_YOUNG | AVANT_FLAG_HEAP)) {
    return 1;
  }
  return 0;
}

void gc_foreach_block_object(Block *b, void (*fn)(AvantHeader *, Block *)) {
  int w;
  /* Every object of the block: the ones the inline path allocated get
   * their start bits first. */
  gc_lazy_touch(b);
  for (w = 0; w < START_WORDS; w++) {
    uint64_t bits = b->start[w];
    while (bits) {
      int bit = __builtin_ctzll(bits);
      size_t off = ((size_t)w * 64 + (size_t)bit) * 8;
      fn((AvantHeader *)(b->base + off), b);
      bits &= bits - 1;
    }
  }
}

void gc_zero_line_marks(Block *list) {
  Block *b;
  for (b = list; b; b = b->next) {
    memset(b->line_mark, 0, LINES_PER_BLOCK);
  }
}

/* The start of a full collection's line marking: the
 * epoch advances, so every line mark of every block
 * is stale at once (no walk of the block lists zeroing them, as before).
 * Epochs run 1..255; past 255 every committed small chunk's line marks
 * are zeroed (one memset of 16 KiB per chunk) and the epoch restarts at
 * 1. Nothing survives a full collection by an old mark: the full mark
 * remarks every live object's lines, and a block entering use has its
 * marks zeroed (gc_block_take, gc_new_block's cache path). */
void gc_line_epoch_advance(void) {
  uint64_t c;
  uint64_t n;
  if (gc_heap.line_epoch < 255) {
    gc_heap.line_epoch++;
    return;
  }
  n = gc_heap.committed >> CHUNK_SHIFT;
  for (c = 0; c < n; c++) {
    if (gc_heap.chunks[c].kind == CHUNK_SMALL) {
      memset(&gc_heap.lines[c * BLOCKS_PER_CHUNK * LINES_PER_BLOCK], 0,
             BLOCKS_PER_CHUNK * LINES_PER_BLOCK);
    }
  }
  gc_heap.line_epoch = 1;
}

/* The start of a full collection: every committed chunk's slice of the
 * mark bitmap cleared with one memset (64 KiB per chunk), instead of a
 * walk over every object's header. */
void gc_clear_side_marks(void) {
  uint64_t c;
  uint64_t n = gc_heap.committed >> CHUNK_SHIFT;
  for (c = 0; c < n; c++) {
    if (gc_heap.chunks[c].kind != CHUNK_FREE) {
      memset(&gc_heap.marks[c * BLOCKS_PER_CHUNK * START_WORDS], 0, BLOCKS_PER_CHUNK * START_WORDS * sizeof(uint64_t));
    }
  }
}

void avant_type_map(uint32_t type_id, uint64_t word_bits) {
  gc_init();
  if (type_id == AVANT_TYPE_PTRS) {
    return;
  }
  if (type_id >= MAX_TYPES) {
    gc_die("type id too large");
  }
  TypeMap *m = &gc_heap.types[type_id];
  if (m->words && m->words != &m->first) {
    free(m->words);
  }
  m->first = word_bits;
  m->words = &m->first;
  m->nchunks = 1;
  m->stride = 0;
  m->nrefs = (uint32_t)__builtin_popcountll(word_bits);
  gc_heap.type_set[type_id] = 1;
  gc_type_refs_update(type_id);
}

/* Registers bits for payload words word_base ..
 * word_base + 63 of type_id (word_base a multiple of 64; later chunks
 * extend the bitmap, so a map may be any length) with an element stride
 * in words (0: one record; > 0: a buffer of repeated elements, every
 * bit below stride). All calls for one id carry the same stride. */
void avant_type_map_at(uint32_t type_id, uint32_t stride_words, uint32_t word_base,
                       uint64_t bits) {
  gc_init();
  if (type_id == AVANT_TYPE_PTRS || type_id == AVANT_TYPE_BYTES) {
    return;
  }
  if (type_id >= MAX_TYPES) {
    gc_die("type id too large");
  }
  if (word_base % 64 != 0) {
    gc_die("type map chunk is not 64-word aligned");
  }
  TypeMap *m = &gc_heap.types[type_id];
  uint32_t chunk = word_base / 64;
  if (!gc_heap.type_set[type_id]) {
    m->first = 0;
    m->words = &m->first;
    m->nchunks = 1;
    m->stride = stride_words;
    m->nrefs = 0;
    gc_heap.type_set[type_id] = 1;
  } else if (m->stride != stride_words) {
    gc_die("type map stride changed");
  }
  if (chunk >= m->nchunks) {
    uint64_t *nw = calloc((size_t)chunk + 1, sizeof(uint64_t));
    if (!nw) {
      gc_stop("out of memory");
    }
    memcpy(nw, m->words, (size_t)m->nchunks * sizeof(uint64_t));
    if (m->words != &m->first) {
      free(m->words);
    }
    m->words = nw;
    m->nchunks = chunk + 1;
  }
  if (stride_words) {
    uint32_t i;
    for (i = 0; i < 64; i++) {
      if (((bits >> i) & 1u) && word_base + i >= stride_words) {
        gc_die("type map bit past the element stride");
      }
    }
  }
  m->nrefs -= (uint32_t)__builtin_popcountll(m->words[chunk]);
  m->words[chunk] = bits;
  m->nrefs += (uint32_t)__builtin_popcountll(bits);
  gc_type_refs_update(type_id);
}
