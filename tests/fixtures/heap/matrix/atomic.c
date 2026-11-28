/* The threaded cells' C half (tests/fixtures/heap/matrix/atomic_*.av, built
 * with `--cc tests/fixtures/heap/matrix/atomic.c`). A cell makes two
 * threads meet one of the words the collector's mutator paths change
 * without a common lock (a header's flag bits, a block's start bits, the
 * committed size): the program's own thread works on its object as Avant
 * code does, and a task calls here to touch the same object's header as
 * another thread's barrier, pin or moved-references report would, through
 * the runtime's own entries. Under ThreadSanitizer a plain access to such
 * a word beside these is a data race it reports; without it the cells
 * check their values like any matrix cell.
 *
 * The shared object is an array's element buffer that is large (a large
 * object never moves) and old, given here by mxa_share before the task
 * starts and taken back by mxa_unshare after its join: the array keeps it
 * alive meanwhile, and nothing here stores a reference into it, so a
 * barrier call here only makes the collector scan more of it. */
#include <stdint.h>

void avant_barrier(void *obj);
void avant_barrier_slot(void *obj, void *slot);
void avant_gc_moved(void *obj);
void avant_pin(void *payload);
void avant_unpin(void *payload);

/* The shared buffer: written before the task starts and after its join,
 * read by the task (relaxed: the word itself is no part of the cell). */
static void *g_buf;

/* ARR is an Array's object: its first word is its element buffer. */
void mxa_share(void *arr) {
  __atomic_store_n(&g_buf, arr ? *(void **)arr : 0, __ATOMIC_RELAXED);
}

void mxa_unshare(void) {
  __atomic_store_n(&g_buf, (void *)0, __ATOMIC_RELAXED);
}

/* N barrier calls on the buffer as a holder named without a slot (a
 * large carded buffer: every card counts, CARD_ALL and REMC set). */
int64_t mxa_barrier(int64_t n) {
  void *b = __atomic_load_n(&g_buf, __ATOMIC_RELAXED);
  int64_t i;
  if (!b) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    avant_barrier(b);
  }
  return n;
}

/* N slot barrier calls on the buffer, slot K of it (a pointer word). */
int64_t mxa_barrier_slot(int64_t n, int64_t k) {
  void **b = __atomic_load_n(&g_buf, __ATOMIC_RELAXED);
  int64_t i;
  if (!b) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    avant_barrier_slot(b, b + k);
  }
  return n;
}

/* N pins of the buffer, each given back at once: PINNED set and cleared. */
int64_t mxa_pin(int64_t n) {
  void *b = __atomic_load_n(&g_buf, __ATOMIC_RELAXED);
  int64_t i;
  if (!b) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    avant_pin(b);
    avant_unpin(b);
  }
  return n;
}

/* N reports that references moved inside the buffer (as a sort does). */
int64_t mxa_moved(int64_t n) {
  void *b = __atomic_load_n(&g_buf, __ATOMIC_RELAXED);
  int64_t i;
  if (!b) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    avant_gc_moved(b);
  }
  return n;
}

/* mxa_share for an array of structs (the same object layout). */
void mxa_share_entries(void *arr) {
  mxa_share(arr);
}

void avant_barrier_at(void *addr);

/* N barrier calls on the object at P named by an address alone (as a
 * store through a struct method's receiver is): a lookup of P's start bit
 * in its block, which the thread allocating in that block writes. */
int64_t mxa_barrier_at(void *p, int64_t n) {
  int64_t i;
  for (i = 0; i < n; i++) {
    avant_barrier_at(p);
  }
  return n;
}

/* avant_gc_stats' result (avant_rt.h: seven counters). */
typedef struct {
  uint64_t collections, young, full, allocated, copied, live, peak;
} MxaStats;

void avant_gc_stats(MxaStats *out);

/* N reads of the program's statistics, which other threads' allocations
 * change meanwhile (the allocated bytes, the heap's peak): their sum's
 * last bit, so the reads are used. */
int64_t mxa_stats(int64_t n) {
  MxaStats st;
  uint64_t t = 0;
  int64_t i;
  for (i = 0; i < n; i++) {
    avant_gc_stats(&st);
    t += st.allocated + st.peak;
  }
  return (int64_t)(t & 1) + n;
}
