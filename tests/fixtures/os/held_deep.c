/* held_deep.av's C half: sleeps and a bounded wait on a flag. */
#define _GNU_SOURCE
#include <stdatomic.h>
#include <stdint.h>
#include <time.h>

static atomic_int hw_flag[4];

static void hw_sleep_ms(int ms) {
  struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
  nanosleep(&ts, NULL);
}

void hw_sleep(int32_t ms) { hw_sleep_ms(ms); }
void hw_set(int32_t i) { atomic_store(&hw_flag[i], 1); }

/* 1 when flag i is set within MS ms, else -1. */
int32_t hw_wait(int32_t i, int32_t ms) {
  for (int32_t t = 0; t < ms; t++) {
    if (atomic_load(&hw_flag[i])) {
      return 1;
    }
    hw_sleep_ms(1);
  }
  return -1;
}
