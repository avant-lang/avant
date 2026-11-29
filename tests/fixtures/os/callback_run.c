/* callback_run.av's C half: a blocking call that calls back once on the
 * caller's thread after DELAY ms, then waits (bounded) for a flag another
 * task sets, as a driver that delivers a reply and then waits for an
 * event. */
#define _GNU_SOURCE
#include <stdatomic.h>
#include <stdint.h>
#include <time.h>

typedef int32_t (*cbw_cb_t)(void *ctx, int32_t k);
static atomic_int cbw_flag[4];

static void cbw_sleep_ms(int ms) {
  struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
  nanosleep(&ts, NULL);
}

void cbw_sleep(int32_t ms) { cbw_sleep_ms(ms); }
void cbw_nap(int32_t ms) { cbw_sleep_ms(ms); }
void cbw_set(int32_t i) { atomic_store(&cbw_flag[i], 1); }

/* 1 when the flag came within WAIT ms after the callback, -1 if not. */
int32_t cbw_call_then_wait(cbw_cb_t f, void *ctx, int32_t i, int32_t delay, int32_t wait) {
  cbw_sleep_ms(delay);
  (void)f(ctx, i);
  for (int32_t t = 0; t < wait; t++) {
    if (atomic_load(&cbw_flag[i])) {
      return 1;
    }
    cbw_sleep_ms(1);
  }
  return -1;
}
