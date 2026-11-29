/* The C half of slots.av: each call sleeps a little, so the calling
   thread stays native while the task's young collections run. */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <string.h>
#include <time.h>

typedef struct BsPair {
  const char *name;
  int64_t n;
} BsPair;

static int g_run = 1;

static void bs_nap(void) {
  struct timespec ts = {0, 20000};
  nanosleep(&ts, NULL);
}

char *bs_echo(const char *s, const char *t, int32_t i) {
  (void)t;
  (void)i;
  bs_nap();
  return (char *)s;
}

int64_t bs_pair(const char *s, BsPair p, int32_t i) {
  bs_nap();
  return (int64_t)strlen(s) + (int64_t)strlen(p.name) + p.n - i;
}

void bs_stop(void) { __atomic_store_n(&g_run, 0, __ATOMIC_RELEASE); }

int32_t bs_running(void) { return __atomic_load_n(&g_run, __ATOMIC_ACQUIRE); }
