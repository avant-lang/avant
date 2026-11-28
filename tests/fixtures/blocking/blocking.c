/* tests/fixtures/blocking/blocking.av: C functions that block, declared
 * `fun blocking` there. Each wait is bounded (BK_LIMIT_MS) and answers -1
 * when it runs out, so a call that holds the collection or the pool's run
 * fails the fixture instead of hanging it. None of these functions calls
 * the runtime: while a blocking call runs, its thread is native, and C
 * touches only C memory and the call's own (pinned) arguments. Built with
 * `--cc tests/fixtures/blocking/blocking.c`. */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#define BK_LIMIT_MS 120000

typedef int32_t (*bk_cb_t)(int32_t k);
typedef int32_t (*bk_ctx_cb_t)(void *ctx, int32_t k);

static pthread_mutex_t bk_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t bk_cv = PTHREAD_COND_INITIALIZER;
static int bk_flags[8];

static void bk_deadline(struct timespec *t, int64_t ms) {
  clock_gettime(CLOCK_REALTIME, t);
  t->tv_sec += ms / 1000;
  t->tv_nsec += (ms % 1000) * 1000000L;
  if (t->tv_nsec >= 1000000000L) {
    t->tv_sec += 1;
    t->tv_nsec -= 1000000000L;
  }
}

static void bk_sleep_ms(int32_t ms) {
  struct timespec d = {ms / 1000, (ms % 1000) * 1000000L};
  while (nanosleep(&d, &d) != 0 && errno == EINTR) {
  }
}

/* Waits until flag i is set (bk_set) or the limit runs out: 1, or -1. */
int32_t bk_wait(int32_t i) {
  struct timespec until;
  int32_t r = 1;
  bk_deadline(&until, BK_LIMIT_MS);
  pthread_mutex_lock(&bk_mu);
  while (!bk_flags[i]) {
    if (pthread_cond_timedwait(&bk_cv, &bk_mu, &until) == ETIMEDOUT) {
      r = bk_flags[i] ? 1 : -1;
      break;
    }
  }
  pthread_mutex_unlock(&bk_mu);
  return r;
}

void bk_set(int32_t i) {
  pthread_mutex_lock(&bk_mu);
  bk_flags[i] = 1;
  pthread_cond_broadcast(&bk_cv);
  pthread_mutex_unlock(&bk_mu);
}

void bk_reset(int32_t i) {
  pthread_mutex_lock(&bk_mu);
  bk_flags[i] = 0;
  pthread_mutex_unlock(&bk_mu);
}

/* A C library's own thread calling back, as nats.c's delivery thread
 * does while the program waits in a synchronous call: a thread starts,
 * calls f n times, and the caller blocks until it is done (a join). */
typedef struct BkRun {
  bk_cb_t f;
  int32_t n;
  int64_t sum;
} BkRun;

static void *bk_run(void *p) {
  BkRun *r = p;
  for (int32_t k = 0; k < r->n; k++) {
    r->sum += r->f(k);
  }
  return NULL;
}

int64_t bk_thread_calls(bk_cb_t f, int32_t n) {
  pthread_t th;
  BkRun r = {f, n, 0};
  if (pthread_create(&th, NULL, bk_run, &r) != 0) {
    return -1;
  }
  struct timespec until;
  bk_deadline(&until, BK_LIMIT_MS);
  if (pthread_timedjoin_np(th, NULL, &until) != 0) {
    return -1;
  }
  return r.sum;
}

/* Calls f n times on the caller's own thread, sleeping a little between
 * calls, as a driver that delivers replies before it returns. */
int64_t bk_here_calls(bk_cb_t f, int32_t n) {
  int64_t sum = 0;
  for (int32_t k = 0; k < n; k++) {
    if (k % 16 == 0) {
      bk_sleep_ms(1);
    }
    sum += f(k);
  }
  return sum;
}

/* The same with a context pointer: an Avant object the program pinned. */
int64_t bk_here_ctx(bk_ctx_cb_t f, void *ctx, int32_t n) {
  int64_t sum = 0;
  for (int32_t k = 0; k < n; k++) {
    sum += f(ctx, k);
  }
  return sum;
}

/* Waits for flag i, then reads the string's bytes: the string must still
 * be where it was when the call began. */
int64_t bk_hold_str(const char *s, int32_t i) {
  if (bk_wait(i) < 0) {
    return -1;
  }
  int64_t h = 0;
  for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
    h = (h * 31 + *p) % 1000000007;
  }
  return h;
}

/* Waits for flag i, then sums the n Ints of the array's elements (the
 * runtime's array: its first word is its element buffer). */
int64_t bk_hold_arr(void *arr, int32_t n, int32_t i) {
  if (bk_wait(i) < 0) {
    return -1;
  }
  const int64_t *xs = *(int64_t *const *)arr;
  int64_t s = 0;
  for (int32_t k = 0; k < n; k++) {
    s += xs[k];
  }
  return s;
}

static char bk_text[] = "from C";

/* Waits for flag i, then answers through out (a C pointer) and returns a
 * string of C's own memory. */
const char *bk_answer(void **out, int32_t i) {
  if (bk_wait(i) < 0) {
    *out = NULL;
    return "timeout";
  }
  *out = bk_text;
  return bk_text;
}

/* Reads the n bytes at p (C memory the out pointer gave). */
int64_t bk_len(const char *p) {
  return p ? (int64_t)strlen(p) : -1;
}

/* A struct passed by value: its string is read after flag i. */
typedef struct BkPair {
  const char *name;
  int64_t n;
} BkPair;

int64_t bk_hold_pair(BkPair p, int32_t i) {
  int64_t h = bk_hold_str(p.name, i);
  return h < 0 ? h : h + p.n;
}
