/* region_trap.av's C half. */
#include <stdint.h>
void avant_gc_defer_enter(void);
void avant_gc_defer_leave(void);
void *avant_alloc(uint64_t nbytes, uint32_t type_id);
/* A no-GC region (avant_rt.h's ABI for C) inside which the runtime traps:
 * an object past one object's storage. In a task the trap is recovered
 * and the region's leave never runs. */
int64_t rg_trap_in_region(int64_t n) {
  void *p;
  avant_gc_defer_enter();
  p = avant_alloc((uint64_t)n, 0);
  avant_gc_defer_leave();
  return p != 0;
}
