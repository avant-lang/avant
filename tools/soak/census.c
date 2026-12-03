/* The soak programs' rest reading (tools/soak.sh): a full collection that
 * returns every free resident byte to the system (avant_gc_release), the C
 * library's free memory given back too (malloc_trim: the connections' and
 * messages' C buffers freed since), then the live heap's bytes as that
 * collection counted them (avant_gc_stats); soak_c_bytes the bytes C holds
 * in use through the C library's allocator (mallinfo2: its chunks in use and
 * its mmapped blocks), an exact count where the resident memory of its
 * arenas depends on how the freed chunks fall.
 * Linked only into the soak programs (`--cc`), through the runtime's
 * exported entry points: the product is not changed. After it, the
 * process's resident memory is its live heap, the runtime's fixed parts and
 * what C holds, with no collector cycle's garbage and no freed C memory in
 * between. */
#include <malloc.h>
#include <stdint.h>

typedef struct {
  uint64_t collections, young_collections, full_collections, allocated_bytes, copied_bytes, live_bytes, peak_heap;
} SoakGcStats;

void avant_gc_release(void);
void avant_gc_stats(SoakGcStats *out);

int64_t soak_census(void) {
  SoakGcStats s;
  avant_gc_release();
  malloc_trim(0);
  avant_gc_stats(&s);
  return (int64_t)s.live_bytes;
}

int64_t soak_c_bytes(void) {
  struct mallinfo2 m = mallinfo2();
  return (int64_t)(m.uordblks + m.hblkhd);
}
