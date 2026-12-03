/* tests/fixtures/os/callback_loop.av: a C library's own event-loop threads
 * calling back into Avant, the shape of nats.c's and libvalkey's async
 * delivery threads. Each loop is a C thread the library starts; it waits
 * in C between callbacks as an event loop does (a short sleep, a
 * condition wait with a timeout, or a poll on a pipe the program can
 * write to), then calls the Avant callback with the context pointer it
 * was given, many times. It never polls a safepoint between callbacks:
 * a thread Avant did not start is native there. When its rounds are done
 * it idles in a condition wait until the program stops it and joins it,
 * or, for a loop started with `exit_in_gc`, it waits until a collection
 * is requested and exits at once, without unregistering (its exit does).
 *
 * The program's own calls (cl_kick, cl_done, cl_stop) never collect;
 * cl_stop joins natively (avant_gc_native_begin/end), the ABI for user C
 * that blocks while Avant threads run. Built with
 * `--cc tests/fixtures/os/callback_loop.c`. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

void avant_gc_native_begin(void);
void avant_gc_native_end(void);
/* The collector's request flag (avant_gc.h): nonzero while a collection
 * is requested or running. */
extern atomic_int avant_gc_requested;

typedef int32_t (*cl_cb_t)(void *ctx, int32_t k);

enum { CL_SLEEP = 0, CL_COND = 1, CL_POLL = 2 };
#define CL_MAX 16

/* A C context for a callback that gets no Avant object: a loop started
 * before the program's first allocation has no Avant value to carry. */
typedef struct ClTally {
  int64_t calls;
  int64_t sum;
} ClTally;

typedef struct ClLoop {
  pthread_t th;
  cl_cb_t cb;
  void *ctx;
  int32_t id, rounds, wait, exit_in_gc;
  int64_t sum;
  pthread_mutex_t mu;
  pthread_cond_t cv;
  int kicks;
  int stop;
  int pipefd[2];
  atomic_int done;    /* its rounds are done */
  atomic_int exited;  /* its thread function returned */
  int saw_request;    /* an exit_in_gc loop exited while a collection was requested */
  int used;
} ClLoop;

static ClLoop cl_loops[CL_MAX];
static ClTally cl_tallies[CL_MAX];

static uint64_t cl_now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

ClTally *cl_tally(int32_t id) {
  return &cl_tallies[id];
}

/* One wait between callbacks, as an event loop's. */
static void cl_wait(ClLoop *l, int32_t i) {
  if (l->wait == CL_SLEEP) {
    struct timespec d = {0, 20000 + (i % 3) * 10000};
    nanosleep(&d, NULL);
  } else if (l->wait == CL_COND) {
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_nsec += 100000;
    if (until.tv_nsec >= 1000000000L) {
      until.tv_sec += 1;
      until.tv_nsec -= 1000000000L;
    }
    pthread_mutex_lock(&l->mu);
    while (l->kicks == 0) {
      if (pthread_cond_timedwait(&l->cv, &l->mu, &until) == ETIMEDOUT) {
        break;
      }
    }
    l->kicks = 0;
    pthread_mutex_unlock(&l->mu);
  } else {
    struct pollfd p = {l->pipefd[0], POLLIN, 0};
    if (poll(&p, 1, 1) > 0 && (p.revents & POLLIN)) {
      char buf[64];
      while (read(l->pipefd[0], buf, sizeof buf) > 0) {
      }
    }
  }
}

static void *cl_run(void *arg) {
  ClLoop *l = arg;
  for (int32_t i = 0; i < l->rounds; i++) {
    if (i > 0) {
      cl_wait(l, i);
    }
    l->sum += l->cb(l->ctx, l->id * 100000 + i);
  }
  atomic_store(&l->done, 1);
  if (l->exit_in_gc) {
    /* Wait (bounded: 20 s) for a collection to be requested, then exit
     * while it is. */
    uint64_t t0 = cl_now_ns();
    unsigned spins = 0;
    for (;;) {
      if (atomic_load(&avant_gc_requested)) {
        l->saw_request = 1;
        break;
      }
      if ((++spins & 4095u) == 0) {
        if (cl_now_ns() - t0 > 20000000000ull) {
          break;
        }
        sched_yield();
      }
    }
  } else {
    /* Idle in the loop until stopped. */
    pthread_mutex_lock(&l->mu);
    while (!l->stop) {
      pthread_cond_wait(&l->cv, &l->mu);
    }
    pthread_mutex_unlock(&l->mu);
  }
  atomic_store(&l->exited, 1);
  return NULL;
}

/* Starts loop ID: ROUNDS callbacks of CB with CTX, waiting as WAIT says
 * between them. Returns 0, or -1 when the slot is in use or the thread
 * cannot start. */
int32_t cl_start(cl_cb_t cb, void *ctx, int32_t id, int32_t rounds, int32_t wait, bool exit_in_gc) {
  if (id < 0 || id >= CL_MAX || cl_loops[id].used) {
    return -1;
  }
  ClLoop *l = &cl_loops[id];
  memset(l, 0, sizeof *l);
  l->used = 1;
  l->cb = cb;
  l->ctx = ctx;
  l->id = id;
  l->rounds = rounds;
  l->wait = wait;
  l->exit_in_gc = exit_in_gc;
  pthread_mutex_init(&l->mu, NULL);
  pthread_cond_init(&l->cv, NULL);
  if (wait == CL_POLL && pipe2(l->pipefd, O_NONBLOCK | O_CLOEXEC) != 0) {
    l->used = 0;
    return -1;
  }
  if (pthread_create(&l->th, NULL, cl_run, l) != 0) {
    l->used = 0;
    return -1;
  }
  return 0;
}

/* The two spellings Avant binds: a callback with an Avant object as its
 * context and one with a C layout (the same C entry). */
int32_t cl_start_obj(cl_cb_t cb, void *ctx, int32_t id, int32_t rounds, int32_t wait, bool exit_in_gc) {
  return cl_start(cb, ctx, id, rounds, wait, exit_in_gc);
}

int32_t cl_start_c(cl_cb_t cb, ClTally *ctx, int32_t id, int32_t rounds, int32_t wait) {
  return cl_start(cb, ctx, id, rounds, wait, false);
}

/* Wakes a waiting loop early, as a library's own wakeup does. */
void cl_kick(int32_t id) {
  ClLoop *l = &cl_loops[id];
  if (!l->used) {
    return;
  }
  if (l->wait == CL_COND) {
    pthread_mutex_lock(&l->mu);
    l->kicks++;
    pthread_cond_signal(&l->cv);
    pthread_mutex_unlock(&l->mu);
  } else if (l->wait == CL_POLL) {
    char b = 1;
    ssize_t w = write(l->pipefd[1], &b, 1);
    (void)w;
  }
}

int32_t cl_done(int32_t id) {
  return atomic_load(&cl_loops[id].done);
}

int32_t cl_exited(int32_t id) {
  return atomic_load(&cl_loops[id].exited);
}

/* Stops loop ID and joins its thread natively; returns the sum of its
 * callbacks' results (-1 for a slot not in use). */
int64_t cl_stop(int32_t id) {
  ClLoop *l = &cl_loops[id];
  if (!l->used) {
    return -1;
  }
  pthread_mutex_lock(&l->mu);
  l->stop = 1;
  pthread_cond_broadcast(&l->cv);
  pthread_mutex_unlock(&l->mu);
  avant_gc_native_begin();
  pthread_join(l->th, NULL);
  avant_gc_native_end();
  if (l->wait == CL_POLL) {
    close(l->pipefd[0]);
    close(l->pipefd[1]);
  }
  pthread_mutex_destroy(&l->mu);
  pthread_cond_destroy(&l->cv);
  l->used = 0;
  return l->sum;
}

int32_t cl_saw_request(int32_t id) {
  return cl_loops[id].saw_request;
}
