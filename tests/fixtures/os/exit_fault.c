/* exit_fault.av's C half: a thread that takes the collector's world lock
 * (avant_rt.h's ABI for C), says so, and faults while it holds it. */
#define _GNU_SOURCE
#include <stdatomic.h>
#include <stdint.h>
#include <time.h>

void avant_world_lock(void);

static atomic_int ef_held;

static void ef_sleep_ms(int ms) {
  struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
  nanosleep(&ts, NULL);
}

/* Takes the lock, sets the flag, waits MS ms (the main thread's exit
 * begins meanwhile), then faults with the lock held. */
int64_t ef_fault_holding(int64_t ms) {
  volatile int *p = (volatile int *)(uintptr_t)8;
  avant_world_lock();
  atomic_store(&ef_held, 1);
  ef_sleep_ms((int)ms);
  return *p;
}

/* 1 once the lock is held, waiting at most MS ms. */
int64_t ef_wait_held(int64_t ms) {
  for (int64_t t = 0; t < ms; t++) {
    if (atomic_load(&ef_held)) {
      return 1;
    }
    ef_sleep_ms(1);
  }
  return 0;
}
