/* sched_getaffinity and CPU_COUNT. */
#define _GNU_SOURCE
#include "avant_rt.h"
#include "avant_gc.h"

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <setjmp.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "avant_chaos.h"

/* ---- The chaos points (avant_chaos.h), in the chaos build only.
 *
 * The points of this file, by number (the kind of place; each kind
 * marks every place of it in this file):
 *   0  before pool_mu is taken (a plain lock or avant_gc_lock)
 *   1  just after pool_mu is taken
 *   2  just before or after pool_mu is given up
 *   3  before a gate bucket's mutex is taken
 *   4  just after a gate bucket's mutex is taken
 *   5  just before or after a gate bucket's mutex is given up
 *   6  before a compare-and-swap or atomic write of a gate's word (the
 *      lock, the unlock, a waiter or poison bit)
 *   7  just after a gate word's compare-and-swap or atomic write
 *   8  before a condition wait (the pool's, a join's, a gate's park)
 *   9  just after a condition wait returns
 *  10  before a signal or broadcast (the pool's, a task's end, a gate's)
 *  11  just after a signal or broadcast
 *  12  before a thread turns native (avant_gc_native_begin)
 *  13  just after a thread is back from native (avant_gc_native_end)
 *  14  before state another thread reads is published or claimed: a job
 *      queued or taken, a task's end (its handle's task word cleared),
 *      a pool thread started, the pool size's word
 *  15  just after such a publish or claim
 * Channels and Mutexes are Avant code (lib/std/sync.av) over the gates:
 * their slots are written under the gate's lock, so the gate's points
 * cover them.
 *
 * At each point the thread's own generator (xorshift64*, seeded from the
 * process's seed and the thread's order of arrival at its first point)
 * draws a number: one in AVANT_CHAOS_YIELD (default 8) yields the CPU,
 * one in AVANT_CHAOS_SLEEP (default 1024) of the others sleeps up to
 * AVANT_CHAOS_SLEEP_US microseconds (default 200); 0 turns either off.
 * The defaults: a yield at one point in eight changes the order of
 * threads contending on a lock often enough that every path of a gate
 * (spin, park, wake) is taken in each run of a hammer fixture; a sleep
 * of up to 200 us (longer than a gate's 2 to 4 us spin, shorter than a
 * scheduler's slice) lets other threads run whole operations inside a
 * window (a waiter between its test and its park, a lock holder between
 * its unlock and its signal). One sleep in 1024 points keeps
 * gate_hammer.av within about four times its time with the points off
 * (measured: 1.5 s off, 3.2 s yields only, 4.1 s with the sleeps); one
 * in 256 took it to 31 s, as a sleep inside a held lock stalls every
 * thread waiting for it. AVANT_CHAOS_SEED
 * sets the process's seed (else the clock and the process id);
 * AVANT_CHAOS_VERBOSE=1 prints it once on stderr, so a failure can be
 * run again with it. A thread's order of arrival depends on the
 * schedule, so a seed makes a run likely, not certain, to repeat.
 * AVANT_CHAOS_POINTS (a number, 0x for hex) keeps only the points
 * whose bit is set. Settings are read once, before main (a
 * constructor: one thread), so a point reads plain words. A point takes
 * no lock and allocates nothing, so one reached in a signal handler
 * (none is) would only yield or sleep. */
#ifdef AVANT_CHAOS
static uint64_t chaos_seed;
static uint64_t chaos_yield_n = 8;
static uint64_t chaos_sleep_n = 1024;
static uint64_t chaos_sleep_us = 200;
static uint64_t chaos_mask = ~0ull;
static unsigned chaos_threads;
static __thread uint64_t chaos_state;

static uint64_t chaos_env(const char *name, uint64_t dflt) {
  const char *v = getenv(name);
  char *end = NULL;
  unsigned long long x;
  if (!v || !*v) {
    return dflt;
  }
  x = strtoull(v, &end, 0);
  return (end && *end == 0) ? (uint64_t)x : dflt;
}

static uint64_t chaos_mix(uint64_t z) {
  z += 0x9E3779B97F4A7C15ull;
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
  return z ^ (z >> 31);
}

__attribute__((constructor)) static void chaos_init(void) {
  struct timespec ts;
  const char *verbose = getenv("AVANT_CHAOS_VERBOSE");
  clock_gettime(CLOCK_REALTIME, &ts);
  chaos_seed = chaos_env("AVANT_CHAOS_SEED",
                         chaos_mix((uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec) ^ (uint64_t)getpid());
  chaos_yield_n = chaos_env("AVANT_CHAOS_YIELD", chaos_yield_n);
  chaos_sleep_n = chaos_env("AVANT_CHAOS_SLEEP", chaos_sleep_n);
  chaos_sleep_us = chaos_env("AVANT_CHAOS_SLEEP_US", chaos_sleep_us);
  chaos_mask = chaos_env("AVANT_CHAOS_POINTS", chaos_mask);
  if (verbose && *verbose && strcmp(verbose, "0") != 0) {
    char line[200];
    int n = snprintf(line, sizeof line,
                     "avant chaos: seed %llu, yield 1 in %llu, sleep 1 in %llu up to %llu us, points 0x%llx\n",
                     (unsigned long long)chaos_seed, (unsigned long long)chaos_yield_n,
                     (unsigned long long)chaos_sleep_n, (unsigned long long)chaos_sleep_us,
                     (unsigned long long)chaos_mask);
    if (n > 0) {
      ssize_t w = write(2, line, (size_t)n < sizeof line ? (size_t)n : sizeof line - 1);
      (void)w;
    }
  }
}

void avant_chaos_point(int where) {
  uint64_t x = chaos_state;
  uint64_t r;
  if (!((chaos_mask >> (where & 63)) & 1)) {
    return;
  }
  if (__builtin_expect(x == 0, 0)) {
    unsigned k = __atomic_add_fetch(&chaos_threads, 1, __ATOMIC_RELAXED);
    x = chaos_mix(chaos_seed ^ ((uint64_t)k * 0xD1B54A32D192ED03ull));
    if (x == 0) {
      x = 1;
    }
  }
  x ^= x >> 12;
  x ^= x << 25;
  x ^= x >> 27;
  chaos_state = x;
  r = x * 0x2545F4914F6CDD1Dull;
  if (chaos_yield_n && (r >> 32) % chaos_yield_n == 0) {
    sched_yield();
  } else if (chaos_sleep_n && chaos_sleep_us && ((r >> 8) & 0xFFFFFF) % chaos_sleep_n == 0) {
    struct timespec ts;
    uint64_t us = 1 + (r & 0xFFFFFFull) % chaos_sleep_us;
    ts.tv_sec = (time_t)(us / 1000000);
    ts.tv_nsec = (long)(us % 1000000) * 1000;
    nanosleep(&ts, NULL);
  }
}
#endif

/*
 * Bounded pool shared by spawn and .parallel.
 * The bound is the program's chosen thread count (avant_chosen_threads:
 * --avant-threads=N or std.sync's set_pool_size, else the CPUs the process
 * may use): at most that many tasks run at once. Workers never touch g_world.
 *
 * Structured completion: a task's handle completes only when its block
 * and every task it spawned have ended. A task counts its unfinished
 * nested tasks (`pending`: one for its own block, one per nested task
 * not ended); its worker goes back to the pool when the block ends, no
 * worker blocks for it, and the last of them to end completes the task
 * and, in turn, counts down the task (or the .parallel) that spawned it,
 * all under pool_mu. A join of the outer task so waits for every task
 * spawned under it, and every array they captured is thawed by then. A
 * task spawned by a .parallel body counts in that .parallel's
 * `remaining`, so the .parallel returns after it too.
 *
 * Join or .parallel from a worker (a nested join) helps instead of
 * waiting for a pool thread: a joined task still queued is taken off the
 * queue and run on the joining worker's stack, and a .parallel's bodies
 * still queued are run there the same way; whatever another worker took,
 * the caller waits for, giving its run back as a gate wait does
 * (worker_wait), so a queued task may start meanwhile. A chain of joins
 * thus ends at a task that runs, and nested parallelism (a recursive
 * split that joins its halves) needs no more threads than the bound.
 *
 * A task waiting on a gate gives its run back: a worker that parks in a
 * Channel's send or recv or for a Mutex (pool_block, from the gate
 * functions below; a short spin before the park keeps its run) stops
 * counting as running,
 * so a queued task may start, on an idle worker or, when every worker
 * is waiting, on a new one, up to POOL_THREAD_LIMIT threads (or the
 * bound, if larger); past the limit the program is told once on
 * standard error and the queued task waits. When the wait ends, the task
 * waits for a run (pool_resume) before it goes on, so the bound holds.
 * Before, as many waiting tasks as the pool had threads kept a queued
 * task from ever starting, and the program hung with no message.
 *
 * A worker beyond the pool's size retires when it has found no job for
 * the retire time (POOL_RETIRE_MS, a minute) since it last ran one: a
 * burst of waiting tasks gets its extra workers, and once it has passed
 * the threads go back to the pool's size (worker_main). The time is long
 * against a steady program's gaps, so a program that waits on a Mutex
 * all the time keeps its workers rather than starting and ending threads.
 * Before, no worker ever exited, and a long-running program kept every
 * thread its worst moment of contention had needed (a pool of 4 grew to
 * 86 threads over hours of rounds that lock one Mutex from many tasks).
 */

/* A spawned block returns an Avant Int (avant_int). */
typedef avant_int (*avant_task_fn)(void *);
/* A .parallel thunk takes the element index as an Avant Int. */
typedef void (*avant_par_fn)(avant_int, void *);

typedef struct AvantTask {
  avant_task_fn fn;
  void *arg;
  int done;
  pthread_cond_t done_cv;
  /* The joins waiting on done_cv now (under pool_mu): the task is freed
   * by its end when none waits, else by the last of them to wake. */
  int waiters;
  /* Roots arg (avant_gc_task_root_add) until fn has returned. */
  AvantGcTaskRoot root;
  /* the block's end on a trap, or null. */
  void (*fail)(void *);
  /* Structured completion (under pool_mu): one for the block, plus one
   * per nested task not yet ended; what spawned it (a task, or a
   * .parallel through one of its bodies), counted down when this task
   * is done; and its queued job, until a worker takes it (a nested
   * join runs it in place). */
  int pending;
  struct AvantTask *parent;
  struct ParDone *parent_par;
  struct Job *job;
  /* The handle the generated code made (AvantJoinHandle, below), rooted
   * from the spawn until the task is done: the block stores its value
   * there (avant_task_handle), a trap leaves its text there, and the
   * task's end clears its task word. */
  AvantGcTaskRoot hroot;
} AvantTask;

/* The JoinHandle: a heap object the generated code makes and holds as a
 * traced reference (compiler/mir/lower_task.av, handle_layout): the
 * task word (the C task until the task is done, then 0), the trap's text
 * and site (heap Strings, null until a trap ends the task), then the
 * block's value, when it has one. The handle holds everything a join
 * reads once the task is done, so the C task lives only as long as the
 * task runs and the joins wait: a handle that is never joined costs the
 * collector one small object, freed with it, and nothing in C memory. */
typedef struct {
  struct AvantTask *task;
  char *what;
  char *site;
} AvantJoinHandle;

/* A .parallel call's completion count and condition, and its context's
 * task root: the context is rooted, not pinned, for
 * the call's duration; a collection moves it like any rooted object and
 * rewrites the root, and each job reads the context from it. */
typedef struct ParDone {
  int remaining;
  pthread_cond_t cv;
  AvantGcTaskRoot root;
  /* The bodies that trapped (each a recovery point: the trap is told
   * when it happens and the body ends), and the trap of the one with the
   * lowest index among them (whichever trapped first in time: the
   * .parallel's own trap is a function of the program, not of the
   * schedule). */
  int trapped;
  int32_t first;
  char *what;
  char *site;
} ParDone;

typedef struct Job {
  int kind;
  int32_t index;
  void *fn;
  void *arg;
  AvantTask *task;
  ParDone *par;
  struct Job *next;
  struct Job *prev;
  /* On the queue (under pool_mu); a .parallel's jobs are one block its
   * call owns and frees (owned), a spawn's job is freed once run. */
  int queued;
  int owned;
} Job;

/* The pool's threads at most: the bound (avant_chosen_threads), or this
 * many when the bound is smaller, so that tasks waiting on gates may
 * hold threads while queued tasks start. */
#define POOL_THREAD_LIMIT 1024

/* How long a worker beyond the pool's size waits idle before it exits,
 * in ms: as Java's ForkJoinPool keeps a spare worker; AVANT_POOL_RETIRE_MS
 * (10 to 86400000) sets it for the runtime's own tests, which cannot wait
 * a minute; not a user knob. */
#define POOL_RETIRE_MS 60000
static long pool_retire_ms = -1;

static pthread_mutex_t pool_mu = PTHREAD_MUTEX_INITIALIZER;
/* The workers waiting for a job, the latest to go idle first (under
 * pool_mu), each on its own condition: a job wakes the worker that went
 * idle last, so under a steady load the same few workers take the jobs
 * and the others stay idle long enough to retire. With one condition
 * for all, the C library's wake order went round every idle worker, each
 * found a job within the retire time, and a pool grown by a burst kept
 * every thread for as long as the load went on. */
typedef struct PoolIdler {
  pthread_cond_t cv;
  struct PoolIdler *next;
  struct PoolIdler *prev;
  int listed;
  int woken;
} PoolIdler;
static PoolIdler *idle_top;
/* Under pool_mu: the jobs on the queue, and the idle workers woken for
 * one that have not looked yet. A job wakes one worker only when the
 * workers already woken do not cover the queue (nor the runs free):
 * several kicks for one job woke as many workers, each down the idle
 * list, so every idle worker kept finding a job, or a wake, within the
 * retire time. */
static long queue_len;
static long pool_waking;
/* Tasks back from a gate wait, waiting for a run. */
static pthread_cond_t resume_cv = PTHREAD_COND_INITIALIZER;
static Job *queue_head;
static Job *queue_tail;
static int pool_started;
/* Under pool_mu: the bound, the thread limit, the workers started, the
 * ones running a task (not waiting on a gate), the ones waiting for a
 * job, the ones started that have not looked for a job yet, the tasks
 * waiting in pool_resume, and whether the limit's message was given. */
static long pool_bound;
static long pool_limit;
static long pool_threads;
static long pool_running;
static long pool_idle;
static long pool_starting;
static long pool_resuming;
static int pool_warned;
static __thread int on_worker;

/* The pool's watchdog: a program whose pool cannot grow may wait for
 * good. When the system refuses the thread a queued task needs (a
 * process limit, a container's pids.max, no memory for a stack) the pool
 * goes on with the threads it has (pool_kick), and a queued task waits
 * for one of them; if every one of them waits on a task that is queued
 * behind them (four tasks in a pool of two, each waiting for all four),
 * none ever frees. The same holds at the pool's own thread limit
 * (POOL_AT_LIMIT), where no growth is tried. So while a growth is
 * refused or stopped at the limit, each wait of a pool
 * task or a join (on a gate, a task's end, a .parallel) is a timed one
 * (pool_cond_wait), and each tick looks at the pool: when a task is
 * queued, no thread is free or starting, every worker waits in one of
 * those waits (none runs, none is inside a blocking C call or a native
 * wait of its own, none waits for a run), and none of them has woken and
 * no task has ended for the watchdog's time, the program stops with a
 * trap naming the refused growth (pool_watch_trap). The time,
 * AVANT_POOL_WATCHDOG_MS, is long against any wait a correct program
 * makes on a loaded machine while the pool is in that state (README);
 * what can still pass it is a program whose every task waits on its main
 * thread, which runs or sleeps all that time without a word to them. Off
 * the refused state the pool pays one load at each such wait, and a
 * count at each task's end and each worker's wake.
 *
 * Under pool_mu: the refusal (its errno; 0: none, cleared by a thread
 * started or the queue found empty), the pool's moves (a task's or a
 * body's end, a worker back from a wait), the moves and the time
 * (CLOCK_MONOTONIC, ms) of the last look that found the pool otherwise,
 * and the workers inside a blocking C call or a native wait outside the
 * pool's own. */
static int pool_refused;
static uint64_t pool_moves;
static uint64_t pool_watch_mark;
static int64_t pool_watch_since;
static long pool_outside;
#define POOL_WATCHDOG_MS 60000
/* pool_refused's value when the growth stops at the pool's own thread
 * limit, not at the system's refusal (no errno is negative). */
#define POOL_AT_LIMIT (-1)
static long pool_watch_ms = -1;
/* The task, or the .parallel whose body, this thread runs now (a nested
 * spawn counts in it). */
static __thread AvantTask *cur_task;
static __thread ParDone *cur_par;
/* This worker's task waits on a gate in the current gate call. */
static __thread int pool_blocked;
/* Above 0 while a callback C makes inside a blocking call runs on this
 * thread (avant_blocking_cb_enter): the task gave its run back for the
 * call, and the callback runs outside the pool's count, its waits too
 * (a contended lock, a nested blocking call, a join): none of them takes
 * a run, so none is kept for the rest of the C call. A wait's end once
 * took the run back, and the task kept it while C went on waiting: with
 * a bounded pool a queued task that would end C's wait never started. */
static __thread int g_pool_off;

static void die_task(const char *msg) {
  fprintf(stderr, "avant runtime: %s\n", msg);
  abort();
}

/* ---- A trap ends its task.
 *
 * A pool worker running a spawned block keeps a recovery point (run_job):
 * a jump buffer, and what the thread had when the block started (its
 * innermost frame record, the gates it held, its C callback depth). A
 * trap of the language (avant_rt_traps.c's trap_tail) on that thread,
 * while no C callback is running inside the block (a trap there stays
 * the process's: C frames would be skipped), hands its text and site to
 * avant_task_trapped, which jumps back to the entry: no unwinding (the
 * collector runs no destructors, and the block's frames are garbage once
 * the frame chain is set back to the entry's). There the task ends:
 * every gate the block still held is poisoned and given up (a Mutex held
 * at the trap: its next `with` is told, avant_gate_lock_with; a no-GC
 * region C opened is left), the
 * block's end on a trap runs (the generated `#fail` thunk: the captured
 * arrays thawed, the captured channels closed), and the join gives
 * the trap as a TaskError. The normal path pays the jump buffer's save
 * at the task's start (_setjmp: no signal mask) and two thread-local
 * stores; a gate's lock and unlock note the gate held (held_push).
 *
 * Not recovered (each a process trap, as before): a trap in a C
 * callback; the runtime's own failures (an allocation past the heap
 * limit, the collector's checks, die_task) and the library traps that do
 * not go through trap_tail; a trap on any other thread (main, an HTTP
 * loop) or in a .parallel body (a .parallel is one expression of its
 * caller, which waits for every body: no task to end).
 *
 * What the collector holds for the block (a `gc.hold`, a `pin` block's
 * pins) ends at the jump: a program that spawns opens them through the
 * pool's own entries (avant_task_pin, avant_task_hold_begin), which note
 * them. A C-layout field's pins stay, as a missing `release` leaves
 * them (memory, never correctness). */
typedef struct AvantRecover {
  jmp_buf jb;
  AvantGcFrame *top;
  int held;
  int cb;
  int pins;
  int32_t bpins;
  int holds;
  /* The thread's gc.hold depth (GcThread.hold) at the recovery point:
   * unwinds any direct avant_gc_hold_begin() calls opened below it. */
  int gc_hold;
  /* The thread's no-GC region depth (GcThread.nogc) at the recovery
   * point: a trap inside a region C opened (avant_gc_defer_enter) skips
   * its leave, and the depth is set back to this. */
  int nogc;
  int arr_holds;
  int hash_probes;
  size_t freeze_vis;
  char *what;
  char *site;
  /* The light jump buffer of a handler's recovery point
   * (avant_task_recover_call): __builtin_setjmp keeps the frame, the
   * stack pointer and the return address only (the function that sets
   * it saves the rest in its frame), about 20 instructions fewer a
   * request than _setjmp's full buffer with its pointer mangling. */
  void *light[5];
  int is_light;
} AvantRecover;

/* The freezes of method calls on elements this thread holds
 * (avant_array.c): their count at a recovery point, and the thaw of
 * those taken below it. */
int avant_array_hold_depth(void);
void avant_array_hold_drop(int n);
/* The hashes whose key's own hash or equality this thread is running
 * (avant_hash.c): their count at a recovery point, and the drop of those
 * noted below it. */
int avant_hash_probe_depth(void);
void avant_hash_probe_drop(int n);
size_t avant_freeze_visit_depth(void);
void avant_freeze_visit_drop(size_t n);

static __thread AvantRecover *g_recover;
static __thread int g_cb_depth;

/* The gates this thread holds, innermost last (their numbers: a word's
 * address is not stable across a collection, its number is): the first
 * HELD_MAX in place, the deeper ones in a list of the thread's own that
 * grows (held_far), so every number is kept however deep the nesting.
 * A slot past HELD_MAX once wrapped onto the first: a trap back at a
 * shallow depth then poisoned the gate the wrapped slot named (one
 * already given up) and left the first one locked for good. */
#define HELD_MAX 32
static __thread uint64_t g_held[HELD_MAX];
static __thread int g_held_n;
static __thread uint64_t *g_held_far;
static __thread int g_held_far_cap;

static __thread void **g_bpins;
static __thread int32_t g_bpin_n;
static __thread int32_t g_bpin_cap;

static pthread_once_t task_tls_once = PTHREAD_ONCE_INIT;
static pthread_key_t task_tls_key;
static int task_tls_keyed;

static void task_tls_exit(void *p) {
  (void)p;
  free(g_held_far);
  g_held_far = NULL;
  g_held_far_cap = 0;
  free(g_bpins);
  g_bpins = NULL;
  g_bpin_n = 0;
  g_bpin_cap = 0;
}

static void task_tls_key_make(void) {
  task_tls_keyed = pthread_key_create(&task_tls_key, task_tls_exit) == 0;
}

static void task_tls_register(void *p) {
  (void)pthread_once(&task_tls_once, task_tls_key_make);
  if (task_tls_keyed) {
    (void)pthread_setspecific(task_tls_key, p);
  }
}

/* The number of the gate held at depth N (0: the outermost). */
static inline uint64_t held_at(int n) {
  return n < HELD_MAX ? g_held[n] : g_held_far[n - HELD_MAX];
}

static __attribute__((noinline, cold)) void held_far(int n, uint64_t id) {
  int k = n - HELD_MAX;
  if (k >= g_held_far_cap) {
    int first = (g_held_far == NULL);
    int cap = g_held_far_cap ? g_held_far_cap * 2 : 32;
    uint64_t *np = (uint64_t *)realloc(g_held_far, (size_t)cap * sizeof(uint64_t));
    if (!np) {
      die_task("out of memory");
    }
    g_held_far = np;
    g_held_far_cap = cap;
    if (first) {
      task_tls_register(np);
    }
  }
  g_held_far[k] = id;
}

/* A lock and an unlock pair up, so the pop needs no test. Noting only
 * inside a recovery point (a pool worker's block) was measured: it saves
 * 3 instructions a lock on the main thread and costs 4 in a task (the
 * recovery point's load and test each way), so every thread notes. */
static inline void held_push(uint64_t id) {
  int n = g_held_n;
  if (__builtin_expect(n < HELD_MAX, 1)) {
    g_held[n] = id;
  } else {
    held_far(n, id);
  }
  g_held_n = n + 1;
}

static inline void held_pop(void) {
  g_held_n--;
}

/* The pins of `pin` blocks and the holds of `gc.hold` this thread has
 * open, through avant_task_pin and avant_task_hold_begin (a program that
 * spawns calls those): a trap that ends the task gives them back. A
 * pinned object does not move, so its address is kept as it is. Past
 * PIN_MAX open pins a trap stays the process's. */
#define PIN_MAX 32
static __thread void *g_pins[PIN_MAX];
static __thread int g_pin_n;
static __thread int g_hold_n;

void avant_task_pin(void *payload) {
  int n = g_pin_n;
  avant_pin(payload);
  if (n < PIN_MAX) {
    g_pins[n] = payload;
  }
  g_pin_n = n + 1;
}

void avant_task_unpin(void *payload) {
  avant_unpin(payload);
  if (g_pin_n > 0) {
    g_pin_n--;
  }
}

void avant_task_hold_begin(void) {
  g_hold_n++;
  avant_gc_hold_begin();
}

void avant_task_hold_end(void) {
  if (g_hold_n > 0) {
    g_hold_n--;
  }
  avant_gc_hold_end();
}

int avant_task_can_recover(void) {
  AvantRecover *r = g_recover;
  return r && g_cb_depth == r->cb && g_pin_n <= PIN_MAX;
}

static char *dup_text(const char *s) {
  size_t n = s ? strlen(s) : 0;
  char *d = (char *)malloc(n + 1);
  if (!d) {
    die_task("out of memory");
  }
  if (n) {
    memcpy(d, s, n);
  }
  d[n] = 0;
  return d;
}

void avant_task_trapped(const char *what, const char *site) {
  AvantRecover *r = g_recover;
  /* The trap is told when it happens, joined or not, in the form a trap
   * that ends the program has (the program's output first). */
  fflush(stdout);
  if (site && *site) {
    fprintf(stderr, "avant runtime: %s at %s\n", what, site);
  } else {
    fprintf(stderr, "avant runtime: %s\n", what);
  }
  r->what = dup_text(what);
  r->site = dup_text(site ? site : "");
  /* The arrays the block's method calls froze are thawed while their
   * holders' frames are still intact. */
  avant_array_hold_drop(r->arr_holds);
  avant_hash_probe_drop(r->hash_probes);
  avant_freeze_visit_drop(r->freeze_vis);
  /* The block's frames are left: the chain is the entry's again. */
  avant_gc_top = r->top;
  if (r->is_light) {
    __builtin_longjmp(r->light, 1);
  }
  longjmp(r->jb, 1);
}

/* A thread's first callback gives it a signal stack if it has none yet
 * (a C thread whose callback never reaches the collector), so a stack
 * overflow in the callback is told (avant_stack.c). */
static __thread int g_cb_stack;

void avant_task_cb_enter(void) {
  g_cb_depth++;
  if (__builtin_expect(!g_cb_stack, 0)) {
    g_cb_stack = 1;
    avant_stack_ensure();
  }
}

void avant_task_cb_leave(void) {
  g_cb_depth--;
}

static void gate_dead(uint64_t id);

static void *worker_main(void *p);

/* Takes W off the idle workers' list (pool_mu held). */
static void idle_unlist(PoolIdler *w) {
  if (!w->listed) {
    return;
  }
  if (w->prev) {
    w->prev->next = w->next;
  } else {
    idle_top = w->next;
  }
  if (w->next) {
    w->next->prev = w->prev;
  }
  w->next = w->prev = NULL;
  w->listed = 0;
}

/* A run is free and a task is queued: an idle worker takes it, else a
 * new worker starts, up to the limit (pool_mu held). Tasks back from a
 * gate wait go first. */
static void pool_kick(void) {
  if (pool_resuming > 0) {
    if (pool_running < pool_bound) {
      AVANT_CHAOS_POINT(10);
      pthread_cond_signal(&resume_cv);
      AVANT_CHAOS_POINT(11);
    }
    return;
  }
  if (!queue_head || pool_running >= pool_bound) {
    return;
  }
  if (pool_idle > 0) {
    /* The worker that went idle last takes it (idle_top); one already
     * woken and on its way counts in pool_idle and takes it when it
     * looks, as a worker starting does. */
    PoolIdler *w = idle_top;
    if (w && pool_waking < queue_len && pool_running + pool_waking < pool_bound) {
      idle_unlist(w);
      w->woken = 1;
      pool_waking++;
      AVANT_CHAOS_POINT(10);
      pthread_cond_signal(&w->cv);
      AVANT_CHAOS_POINT(11);
    }
    return;
  }
  if (pool_starting > 0) {
    /* A worker on its way takes the job when it first looks. */
    return;
  }
  if (pool_threads < pool_limit) {
    pthread_t th;
    int err;
    AVANT_CHAOS_POINT(14);
    err = pthread_create(&th, NULL, worker_main, NULL);
    if (err != 0) {
      if (!pool_refused) {
        pool_watch_since = 0;
      }
      __atomic_store_n(&pool_refused, err, __ATOMIC_RELAXED);
      /* The system starts no thread now (a process limit, a
       * container's pids.max, no memory for a stack): the pool goes on
       * with the threads it has, which is at least one (ensure_pool);
       * the queued task waits for one of them to be free, as past the
       * limit, and the next kick tries to start a thread again. The
       * program is told once. */
      if (!pool_warned) {
        pool_warned = 1;
        fprintf(stderr,
                "avant runtime: the task pool cannot start another thread (%s); it goes on with its %ld threads, "
                "a queued task waits for one of them to be free, and a thread is tried again when one is needed\n",
                strerror(err), pool_threads);
      }
      return;
    }
    AVANT_CHAOS_POINT(15);
    pthread_detach(th);
    __atomic_store_n(&pool_refused, 0, __ATOMIC_RELAXED);
    pool_threads++;
    pool_starting++;
    return;
  }
  /* At the limit the pool cannot grow either: the watchdog watches it
   * as a refused growth (POOL_AT_LIMIT for its errno). */
  if (!pool_refused) {
    pool_watch_since = 0;
  }
  __atomic_store_n(&pool_refused, POOL_AT_LIMIT, __ATOMIC_RELAXED);
  if (!pool_warned) {
    pool_warned = 1;
    fprintf(stderr,
            "avant runtime: tasks are queued while the pool's %ld threads are all taken, some by tasks waiting on a "
            "Channel or a Mutex, and the pool starts no more (its limit is %ld threads); the queued tasks wait for a "
            "thread to be free (--avant-threads=N bounds the tasks that run at once, and a task that waits lets a queued "
            "one start while threads remain)\n",
            pool_threads, pool_limit);
  }
}

static void enqueue_one(Job *job) {
  AVANT_CHAOS_POINT(14);
  job->next = NULL;
  job->prev = queue_tail;
  job->queued = 1;
  if (queue_tail) {
    queue_tail->next = job;
  } else {
    queue_head = job;
  }
  queue_tail = job;
  queue_len++;
  AVANT_CHAOS_POINT(15);
}

static void enqueue(Job *job) {
  enqueue_one(job);
  pool_kick();
}

/* Takes a queued job off the queue (pool_mu held): the head, for a
 * worker, or one a nested join runs in place. */
static void unlink_job(Job *job) {
  AVANT_CHAOS_POINT(14);
  if (job->prev) {
    job->prev->next = job->next;
  } else {
    queue_head = job->next;
  }
  if (job->next) {
    job->next->prev = job->prev;
  } else {
    queue_tail = job->prev;
  }
  job->next = job->prev = NULL;
  job->queued = 0;
  queue_len--;
  if (job->kind == 1) {
    job->task->job = NULL;
  }
  AVANT_CHAOS_POINT(15);
}

/* The worker's task is about to wait on a gate (a bucket's mutex may be
 * held: the lock order is bucket, then pool_mu). Once per gate call.
 * OUTSIDE: the wait is not one of the pool's own (a blocking C call, a
 * native wait of the program's): the watchdog never stops the program
 * while a worker is in one. */
static void pool_block_as(int outside) {
  if (!on_worker || pool_blocked) {
    return;
  }
  pool_blocked = 1 + outside;
  AVANT_CHAOS_POINT(0);
  pthread_mutex_lock(&pool_mu);
  AVANT_CHAOS_POINT(1);
  pool_running--;
  pool_outside += outside;
  pool_kick();
  AVANT_CHAOS_POINT(2);
  pthread_mutex_unlock(&pool_mu);
  AVANT_CHAOS_POINT(2);
}

static void pool_block(void) {
  pool_block_as(0);
}

/* The gate call that waited is done (no bucket's mutex held): the task
 * waits for a run, natively, before it goes on. */
static void pool_resume(void) {
  int was = pool_blocked;
  if (!was || g_pool_off) {
    return;
  }
  pool_blocked = 0;
  AVANT_CHAOS_POINT(0);
  avant_gc_lock(&pool_mu);
  AVANT_CHAOS_POINT(1);
  pool_outside -= was - 1;
  pool_moves++;
  pool_resuming++;
  while (pool_running >= pool_bound) {
    AVANT_CHAOS_POINT(8);
    avant_gc_cond_wait(&resume_cv, &pool_mu);
    AVANT_CHAOS_POINT(9);
  }
  pool_resuming--;
  pool_running++;
  pool_kick();
  AVANT_CHAOS_POINT(2);
  pthread_mutex_unlock(&pool_mu);
  AVANT_CHAOS_POINT(2);
}

/* The retire time (POOL_RETIRE_MS, or AVANT_POOL_RETIRE_MS from 10 to
 * 86400000). Read once. */
static long pool_retire_limit(void) {
  long ms = __atomic_load_n(&pool_retire_ms, __ATOMIC_RELAXED);
  if (ms < 0) {
    ms = POOL_RETIRE_MS;
    pthread_mutex_lock(&avant_env_mu);
    {
      const char *v = getenv("AVANT_POOL_RETIRE_MS");
      if (v && *v) {
        char *end = NULL;
        long x = strtol(v, &end, 10);
        if (end && *end == 0 && x >= 10 && x <= 86400000) {
          ms = x;
        }
      }
    }
    pthread_mutex_unlock(&avant_env_mu);
    __atomic_store_n(&pool_retire_ms, ms, __ATOMIC_RELAXED);
  }
  return ms;
}

/* The watchdog's time: AVANT_POOL_WATCHDOG_MS, milliseconds from 100
 * to 86400000, else POOL_WATCHDOG_MS; 0 turns it off. Read once. */
static long pool_watch_limit(void) {
  long ms = __atomic_load_n(&pool_watch_ms, __ATOMIC_RELAXED);
  if (ms < 0) {
    ms = POOL_WATCHDOG_MS;
    pthread_mutex_lock(&avant_env_mu);
    {
      const char *v = getenv("AVANT_POOL_WATCHDOG_MS");
      if (v && *v) {
        char *end = NULL;
        long x = strtol(v, &end, 10);
        if (end && *end == 0 && (x == 0 || (x >= 100 && x <= 86400000))) {
          ms = x;
        }
      }
    }
    pthread_mutex_unlock(&avant_env_mu);
    __atomic_store_n(&pool_watch_ms, ms, __ATOMIC_RELAXED);
  }
  return ms;
}

static int64_t pool_mono_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* One look at the pool while a growth is refused (pool_mu held): 1 when
 * it has been stuck for the watchdog's time (the file's comment above),
 * 0 otherwise; the refusal is dropped once no task is queued. */
static int pool_watch_due(void) {
  int64_t now;
  long limit = pool_watch_limit();
  if (!pool_refused || limit == 0) {
    return 0;
  }
  if (!queue_head) {
    __atomic_store_n(&pool_refused, 0, __ATOMIC_RELAXED);
    return 0;
  }
  now = pool_mono_ms();
  if (pool_idle > 0 || pool_starting > 0 || pool_running > 0 || pool_resuming > 0 || pool_outside > 0 ||
      pool_moves != pool_watch_mark || pool_watch_since == 0) {
    pool_watch_mark = pool_moves;
    pool_watch_since = now;
    return 0;
  }
  /* Stuck at this tick: the thread the queued task needs is asked for
   * again (a refusal may pass: a process limit's other processes end). */
  pool_kick();
  if (!pool_refused) {
    return 0;
  }
  return now - pool_watch_since >= limit;
}

/* The pool is stuck: the program ends as a trap does (its output first,
 * its children stopped, status 1). Never a task's trap: the program
 * cannot go on, whichever task the watchdog's tick came on. Called with
 * no lock held, the thread running. */
static __attribute__((noreturn, cold, noinline)) void pool_watch_trap(int err, long threads, long ms) {
  avant_exit_claim();
  fflush(stdout);
  if (err == POOL_AT_LIMIT) {
    fprintf(stderr,
            "avant runtime: the task pool has reached its limit of %ld threads, and every one of them has waited for "
            "%ld ms with a task queued that only a new thread could run: the program cannot go on (its tasks wait "
            "for more tasks than the limit; AVANT_POOL_WATCHDOG_MS waits longer)\n",
            threads, ms);
    avant_stop_children();
    exit(1);
  }
  fprintf(stderr,
          "avant runtime: the task pool cannot start another thread (%s), and every one of its %ld threads has "
          "waited for %ld ms with a task queued that only a new thread could run: the program cannot go on (the "
          "system refuses threads: a process limit such as `ulimit -u`, a container's pids.max, or no memory for a "
          "stack)\n",
          strerror(err), threads, ms);
  avant_stop_children();
  exit(1);
}

/* A wait of a pool task or a join on CV with M held (M a bucket's mutex,
 * or pool_mu), the thread running: a native wait, as avant_gc_cond_wait,
 * which may return without a signal (every caller waits in a loop on its
 * condition). While a growth is refused, the wait is a timed one whose
 * ticks look at the pool (pool_watch_due) and go back to waiting without
 * letting M go, so no signal is missed between two ticks and a tick is
 * no move of the pool; the wait ends at a signal, or when the refusal
 * has gone. */
static pthread_once_t cond_mono_once = PTHREAD_ONCE_INIT;
static pthread_condattr_t cond_mono_attr;
static int cond_mono_ok = 0;

static void cond_mono_init(void) {
  if (pthread_condattr_init(&cond_mono_attr) == 0 &&
      pthread_condattr_setclock(&cond_mono_attr, CLOCK_MONOTONIC) == 0) {
    cond_mono_ok = 1;
  }
}

static int cond_init_monotonic(pthread_cond_t *cv) {
  pthread_once(&cond_mono_once, cond_mono_init);
  return pthread_cond_init(cv, cond_mono_ok ? &cond_mono_attr : NULL);
}

static __attribute__((noinline, cold)) void pool_cond_wait_watched(pthread_cond_t *cv, pthread_mutex_t *m) {
  long limit = pool_watch_limit();
  long tick = limit / 8 < 10 ? 10 : limit / 8 > 1000 ? 1000 : limit / 8;
  int stop = 0;
  int err = 0;
  long threads = 0;
  avant_gc_native_begin();
  for (;;) {
    struct timespec dl;
    int still;
    clock_gettime(CLOCK_MONOTONIC, &dl);
    dl.tv_sec += tick / 1000;
    dl.tv_nsec += (tick % 1000) * 1000000L;
    if (dl.tv_nsec >= 1000000000L) {
      dl.tv_sec++;
      dl.tv_nsec -= 1000000000L;
    }
    AVANT_CHAOS_POINT(8);
    if (pthread_cond_timedwait(cv, m, &dl) != ETIMEDOUT) {
      break;
    }
    AVANT_CHAOS_POINT(9);
    if (m != &pool_mu) {
      pthread_mutex_lock(&pool_mu);
    }
    stop = pool_watch_due();
    err = pool_refused;
    still = err != 0;
    threads = pool_threads;
    if (m != &pool_mu) {
      pthread_mutex_unlock(&pool_mu);
    }
    if (stop || !still) {
      break;
    }
  }
  /* Back to running without M, as the end of a native wait that meets a
   * collection does, and M taken again as at a collecting entry. */
  pthread_mutex_unlock(m);
  avant_gc_native_end();
  if (stop) {
    pool_watch_trap(err, threads, limit);
  }
  avant_gc_lock(m);
}

static inline void pool_cond_wait(pthread_cond_t *cv, pthread_mutex_t *m) {
  if (__builtin_expect(__atomic_load_n(&pool_refused, __ATOMIC_RELAXED) == 0, 1)) {
    avant_gc_cond_wait(cv, m);
    return;
  }
  pool_cond_wait_watched(cv, m);
}

/* A task about to wait natively outside a gate (std.process's signal
 * reader blocked on its pipe): it stops counting as running, as in a
 * channel's recv, so a queued task may start; the end waits for a run
 * as a gate's wait does. No lock may be held across the pair. */
void avant_task_wait_begin(void) {
  pool_block_as(1);
}

void avant_task_wait_end(void) {
  pool_resume();
}

/* The runtime's own native waits a task can reach through the standard
 * library (a child process's wait, a file or a pipe's read and write, a
 * directory walk, a sleep, the HTTP and WebSocket clients' connect, loop
 * and waits): the task gives its run back while it waits, as a gate's
 * wait and a `fun blocking` call do, so a queued task starts on a free
 * run (a new thread when every thread waits), and takes a run again
 * after; before, such a wait kept its run, and as many tasks waiting on
 * processes or servers as the pool had runs kept every queued task from
 * starting until one of them returned, for good when the queued task was
 * what they waited for. avant_task_run_give goes before the wait, with
 * the thread still running (it takes pool_mu); avant_task_run_take after
 * it, with the thread running again and nothing of the wait held (a
 * child's wait slot released first): it waits for a run, natively. Off a
 * pool worker, and inside a blocking call's callback or another wait
 * that gave the run already, they do nothing. A wait in the watchdog's
 * terms is outside the pool's own (pool_block_as(1)): a worker in one is
 * never read as stuck. The flag is per thread: such waits never nest. */
static __thread int g_run_given;

void avant_task_run_give(void) {
  if (!on_worker || pool_blocked || g_pool_off) {
    return;
  }
  pool_block_as(1);
  g_run_given = 1;
}

void avant_task_run_take(void) {
  if (!g_run_given) {
    return;
  }
  g_run_given = 0;
  pool_resume();
}

/* A task's HTTP serve (std.http's Server.serve, called in a task): its
 * run is given back for the whole serve, which waits for its loops as a
 * blocking call waits for C, and the handlers the serving thread runs
 * meanwhile run outside the pool's count (g_pool_off, as a callback
 * inside a blocking call): their gate waits, joins and native waits
 * neither give nor take a run. Before, a task serving kept its run, and
 * in a pool of 2 two tasks serving kept their own clients' tasks from
 * starting, for good. Returns whether it gave the run; end takes it again. */
int avant_task_serve_begin(void) {
  if (!on_worker || pool_blocked || g_pool_off) {
    return 0;
  }
  pool_block_as(1);
  g_pool_off++;
  return 1;
}

void avant_task_serve_end(int given) {
  if (!given) {
    return;
  }
  g_pool_off--;
  pool_resume();
}

/* A call of a `fun blocking` (compiler/mir/lower_ffi.av): the generated
 * code pins the call's heap arguments, then calls avant_blocking_begin,
 * the C function, avant_blocking_end, and unpins. Between begin and end
 * the thread is native: other threads' collections go on without it
 * (they find it native and never wait for it), so the C function may
 * block for as long as it likes, or wait for another thread that needs a
 * collection (a C library's own thread calling back into Avant). In a
 * task it also stops counting as running in the pool, as a gate's wait
 * does, so a queued task starts at once; the end waits for a run before
 * the task goes on. What C reads of the heap meanwhile is only what the
 * pins keep in place: the arguments and an array's or a Buf's elements.
 * g_blocking is 1 while the thread is native inside such a call, so that
 * a C callback running on this thread inside it (C calling back before
 * it returns) rejoins the collector first (avant_blocking_cb_enter). No
 * lock may be held across the pair. */
static __thread int g_blocking;

void avant_blocking_begin(void) {
  pool_block_as(1);
  AVANT_CHAOS_POINT(12);
  g_blocking = 1;
  avant_gc_native_begin();
}

void avant_blocking_end(void) {
  avant_gc_native_end();
  g_blocking = 0;
  AVANT_CHAOS_POINT(13);
  pool_resume();
}

/* A blocking call's pins: avant_blocking_mark before them, then
 * avant_blocking_pin for each heap argument (with_buf: an Array's or a
 * Buf's element buffer too, its first word, which C reads in place), and
 * avant_blocking_release(mark) after the call gives back every pin taken
 * since the mark. The pinned values are kept on a thread-local stack the
 * collector does not read: a pinned object never moves and the pins are
 * roots, so the stack holds them as C would. Kept apart from the
 * generated code's locals so that nothing of the call's arguments is
 * read from the frame record while the thread is native (another thread's
 * collection rewrites those slots). A value that is not a heap object (a
 * literal string, NULL) takes no pin. */
int32_t avant_blocking_mark(void) {
  return g_bpin_n;
}

static void bpin_push(void *p) {
  if (g_bpin_n == g_bpin_cap) {
    int first = (g_bpins == NULL);
    int32_t cap = g_bpin_cap ? g_bpin_cap * 2 : 16;
    void **np = (void **)realloc(g_bpins, (size_t)cap * sizeof(void *));
    if (!np) {
      die_task("out of memory");
    }
    g_bpins = np;
    g_bpin_cap = cap;
    if (first) {
      task_tls_register(np);
    }
  }
  g_bpins[g_bpin_n++] = p;
}

/* gc-lint: holds nothing (the values are pinned before they are kept, and a pin is a root). */
void avant_blocking_pin(void *obj, int32_t with_buf) {
  if (!obj) {
    return;
  }
  avant_pin(obj);
  bpin_push(obj);
  if (with_buf) {
    void *buf = *(void **)obj;
    if (buf) {
      avant_pin(buf);
      bpin_push(buf);
    }
  }
}

/* gc-lint: holds nothing (the pins given back are the collector's). */
void avant_blocking_release(int32_t mark) {
  while (g_bpin_n > mark) {
    avant_unpin(g_bpins[--g_bpin_n]);
  }
}

/* A C callback's first act in a program that declares a blocking `fun`,
 * before the thunk opens its frame: when C calls back on a thread that is
 * native inside a blocking call, the thread rejoins the collector (it
 * waits while a collection runs) and 1 is returned, so that
 * avant_blocking_cb_leave makes it native again when the callback
 * returns to C; otherwise nothing changes and 0 is returned (a thread C
 * started is returned to running by the callback's frame, as before).
 * The callback's arguments come from C, which holds no heap address the
 * pins do not keep in place, so nothing the thunk holds moves while it
 * waits here. */
int32_t avant_blocking_cb_enter(void) {
  if (!g_blocking) {
    return 0;
  }
  g_blocking = 0;
  g_pool_off++;
  avant_gc_native_end();
  return 1;
}

void avant_blocking_cb_leave(int32_t was) {
  if (!was) {
    return;
  }
  g_pool_off--;
  g_blocking = 1;
  avant_gc_native_begin();
}

/* The program's one chosen thread count: --avant-threads=N, which the
 * generated startup records, or std.sync's set_pool_size, else the CPUs
 * the process may use. The pool and the HTTP server's loop count both
 * read this one value. One atomic word holds it (0: not chosen) and the
 * POOL_SIZE_FIXED bit, set when the pool starts or a server takes its
 * loop count from it (avant_pool_size_fix): a set after that traps, so a
 * program never believes a size that does not hold. The word costs a
 * spawn nothing: only the pool's start reads it. */
#define POOL_SIZE_FIXED (1L << 40)
static long g_pool_size;

void avant_set_flag_threads(long n) {
  AVANT_CHAOS_POINT(14);
  __atomic_store_n(&g_pool_size, n, __ATOMIC_RELEASE);
  AVANT_CHAOS_POINT(15);
}

/* std.sync's set_pool_size(n), n in 1..AVANT_POOL_SIZE_MAX (std.sync
 * checks the range first, naming the program's call): 0 when set, 1
 * when the size was already fixed (std.sync raises that trap). */
avant_int avant_set_pool_size(avant_int n) {
  char msg[160];
  long s;
  if (n < 1 || n > AVANT_POOL_SIZE_MAX) {
    snprintf(msg, sizeof msg, "sync.set_pool_size(%lld): the thread pool's size is from 1 to %d", (long long)n,
             AVANT_POOL_SIZE_MAX);
    avant_trap_text(msg);
  }
  s = __atomic_load_n(&g_pool_size, __ATOMIC_ACQUIRE);
  for (;;) {
    if (s & POOL_SIZE_FIXED) {
      return 1;
    }
    AVANT_CHAOS_POINT(14);
    if (__atomic_compare_exchange_n(&g_pool_size, &s, (long)n, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
      AVANT_CHAOS_POINT(15);
      return 0;
    }
  }
}

/* The CPUs this process may run on: its affinity
 * mask (sched_getaffinity, CPU_COUNT), which `taskset`, a container's
 * cpuset and numactl set; the online processor count only when the mask
 * cannot be read. A mask past CPU_SETSIZE is read with a set sized to
 * it. A cgroup's CPU quota (cpu.max) is not read. The
 * pool's bound and `avant test`'s default --jobs both read it, once. */
avant_int avant_usable_cpus(void) {
  cpu_set_t set;
  CPU_ZERO(&set);
  if (sched_getaffinity(0, sizeof(set), &set) == 0) {
    int n = CPU_COUNT(&set);
    if (n > 0) {
      return n;
    }
  } else {
    int max = CPU_SETSIZE * 2;
    while (max <= 1 << 20) {
      cpu_set_t *big = CPU_ALLOC((size_t)max);
      size_t size = CPU_ALLOC_SIZE((size_t)max);
      int n = 0;
      int ok = 0;
      if (!big) {
        break;
      }
      CPU_ZERO_S(size, big);
      if (sched_getaffinity(0, size, big) == 0) {
        n = CPU_COUNT_S(size, big);
        ok = 1;
      }
      CPU_FREE(big);
      if (ok && n > 0) {
        return n;
      }
      if (ok) {
        break;
      }
      max *= 2;
    }
  }
  long n = sysconf(_SC_NPROCESSORS_ONLN);
  if (n < 1) {
    n = 1;
  }
  return (avant_int)n;
}

avant_int avant_chosen_threads(void) {
  long n = __atomic_load_n(&g_pool_size, __ATOMIC_ACQUIRE) & ~POOL_SIZE_FIXED;
  if (n > 0) {
    return (avant_int)n;
  }
  return avant_usable_cpus();
}

/* The chosen count, fixed from now on (the pool's start, a server's
 * loop count). */
avant_int avant_pool_size_fix(void) {
  AVANT_CHAOS_POINT(14);
  __atomic_fetch_or(&g_pool_size, POOL_SIZE_FIXED, __ATOMIC_ACQ_REL);
  AVANT_CHAOS_POINT(15);
  return avant_chosen_threads();
}

/*
 * The cache tile of a loop nest (compiler/mir/tile.av, which calls this
 * once where a tiled nest starts): how many items of `bytes` each fit in
 * this thread's share of cache `level`, as a multiple of `unit` and at
 * least `unit`: level 2, the block of columns, the whole L2 when the
 * thread has its L2 alone; level 3, the panel of rows, half of its share
 * of the L3. Sizes the C library cannot read are taken as 256 KiB (L2)
 * and 2 MiB (L3). 1 << 30 (the nest runs as one block, as without a
 * cache tile) for level 2 when two of the
 * program's threads share an L2 (SMT siblings: measured on matrix
 * multiply, a block re-reads the first operand's rows through the L1 the
 * siblings share more than it saves of the L3; one thread per L2 gains).
 *
 * Read once: each level's size (sysconf, the C library's reading of the
 * CPU's own report) and how many CPUs share one instance of it (cpu0's
 * shared_cpu_list in sysfs; one when unreadable). The share is the
 * instance's size divided among the threads the program runs on it: the
 * pool's bound once the pool runs (the chosen thread count, an explicit
 * one included), else one thread, spread evenly over the instances the
 * process's CPUs reach. AVANT_TILE_CACHE_L2 and AVANT_TILE_CACHE_L3 (in
 * bytes) replace a detected size: tests/cases/test_loop_tiles.av sets them
 * to reach the cache tile with small sizes; not a user knob.
 */
static long tile_cache_size[4];
static long tile_cache_cpus[4];
static int tile_cache_read;

static long tile_cpus_in_list(const char *path) {
  char buf[256];
  long n = 0;
  size_t len;
  size_t k = 0;
  FILE *fp = fopen(path, "re");
  if (!fp) {
    return 1;
  }
  len = fread(buf, 1, sizeof(buf) - 1, fp);
  fclose(fp);
  buf[len] = 0;
  while (k < len) {
    long a = 0;
    long b;
    int digits = 0;
    while (buf[k] >= '0' && buf[k] <= '9') {
      a = a * 10 + (buf[k] - '0');
      k++;
      digits++;
    }
    if (!digits) {
      break;
    }
    b = a;
    if (buf[k] == '-') {
      k++;
      b = 0;
      while (buf[k] >= '0' && buf[k] <= '9') {
        b = b * 10 + (buf[k] - '0');
        k++;
      }
    }
    if (b >= a) {
      n += b - a + 1;
    }
    if (buf[k] != ',') {
      break;
    }
    k++;
  }
  return n > 0 ? n : 1;
}

static long tile_env_size(const char *name, long dflt) {
  long res = dflt;
  pthread_mutex_lock(&avant_env_mu);
  {
    const char *v = getenv(name);
    if (v && *v) {
      char *end = NULL;
      long x = strtol(v, &end, 10);
      if (end && *end == 0 && x > 0) {
        res = x;
      }
    }
  }
  pthread_mutex_unlock(&avant_env_mu);
  return res;
}

/* The sizes used when the C library cannot read the caches (some
 * virtual machines, other C libraries, CPUs it does not know): small
 * enough for any x86-64 CPU of the last decade, one CPU per instance. */
#define TILE_FALLBACK_L2 (256L * 1024)
#define TILE_FALLBACK_L3 (2048L * 1024)

static void tile_cache_init(void) {
  long l2 = sysconf(_SC_LEVEL2_CACHE_SIZE);
  long l3 = sysconf(_SC_LEVEL3_CACHE_SIZE);
  /* AVANT_TILE_CACHE_UNKNOWN=1 takes every reading as failed:
   * tests/cases/test_loop_tiles.av reaches the fixed sizes with it; not
   * a user knob. */
  int unknown;
  pthread_mutex_lock(&avant_env_mu);
  {
    const char *unk = getenv("AVANT_TILE_CACHE_UNKNOWN");
    unknown = unk && strcmp(unk, "1") == 0;
  }
  pthread_mutex_unlock(&avant_env_mu);
  if (unknown || l2 <= 0) {
    l2 = TILE_FALLBACK_L2;
  }
  if (unknown || l3 <= 0) {
    l3 = TILE_FALLBACK_L3;
  }
  tile_cache_size[2] = tile_env_size("AVANT_TILE_CACHE_L2", l2);
  tile_cache_size[3] = tile_env_size("AVANT_TILE_CACHE_L3", l3);
  if (unknown) {
    tile_cache_cpus[2] = 1;
    tile_cache_cpus[3] = 1;
  } else {
    tile_cache_cpus[2] = tile_cpus_in_list("/sys/devices/system/cpu/cpu0/cache/index2/shared_cpu_list");
    tile_cache_cpus[3] = tile_cpus_in_list("/sys/devices/system/cpu/cpu0/cache/index3/shared_cpu_list");
  }
}

avant_int avant_tile_fit(avant_int bytes, avant_int level, avant_int unit) {
  long size;
  long cpus;
  long instances;
  long threads = 1;
  long per;
  long n;
  if (unit < 1) {
    unit = 1;
  }
  if (level < 2 || level > 3 || bytes <= 0) {
    return (avant_int)(1L << 30);
  }
  static pthread_once_t tile_cache_once = PTHREAD_ONCE_INIT;
  pthread_once(&tile_cache_once, tile_cache_init);
  size = tile_cache_size[level];
  if (size <= 0) {
    return (avant_int)(1L << 30);
  }
  if (__atomic_load_n(&pool_started, __ATOMIC_ACQUIRE)) {
    threads = __atomic_load_n(&pool_bound, __ATOMIC_RELAXED);
  }
  if (threads < 1) {
    threads = 1;
  }
  cpus = (long)avant_usable_cpus();
  instances = cpus / tile_cache_cpus[level];
  if (instances < 1) {
    instances = 1;
  }
  per = (threads + instances - 1) / instances;
  if (level == 2) {
    if (per > 1) {
      return (avant_int)(1L << 30);
    }
    n = size / (long)bytes;
  } else {
    n = size / per / 2 / (long)bytes;
  }
  if (n > (1L << 30)) {
    n = 1L << 30;
  }
  n -= n % (long)unit;
  if (n < (long)unit) {
    n = (long)unit;
  }
  return (avant_int)n;
}

/* The pool's thread limit for a bound of n: POOL_THREAD_LIMIT, or n when
 * larger. AVANT_POOL_THREAD_LIMIT (2 to POOL_THREAD_LIMIT) can only
 * lower it, never below n: tests/cases/test_threads.av sets it to reach
 * the limit's message with a few waiting tasks; not a user knob. */
static long pool_thread_limit(long n) {
  long lim = POOL_THREAD_LIMIT;
  pthread_mutex_lock(&avant_env_mu);
  {
    const char *v = getenv("AVANT_POOL_THREAD_LIMIT");
    if (v && *v) {
      char *end = NULL;
      long x = strtol(v, &end, 10);
      if (end && *end == 0 && x >= 2 && x < lim) {
        lim = x;
      }
    }
  }
  pthread_mutex_unlock(&avant_env_mu);
  return n > lim ? n : lim;
}

/* Called at a collecting entry (spawn, .parallel): pool_mu through
 * avant_gc_lock (native while contended). */
static void ensure_pool(void) {
  long n;
  long i;
  AVANT_CHAOS_POINT(0);
  avant_gc_lock(&pool_mu);
  AVANT_CHAOS_POINT(1);
  if (pool_started) {
    pthread_mutex_unlock(&pool_mu);
    AVANT_CHAOS_POINT(2);
    return;
  }
  n = (long)avant_pool_size_fix();
  __atomic_store_n(&pool_bound, n, __ATOMIC_RELAXED);
  pool_limit = pool_thread_limit(n);
  pool_threads = n;
  pool_starting = n;
  {
    pthread_t th0;
    int err0;
    AVANT_CHAOS_POINT(14);
    err0 = pthread_create(&th0, NULL, worker_main, NULL);
    if (err0 != 0) {
      pool_threads = 0;
      pool_starting = 0;
      AVANT_CHAOS_POINT(2);
      pthread_mutex_unlock(&pool_mu);
      {
        char what[160];
        snprintf(what, sizeof what, "cannot start a thread for the task pool: %s", strerror(err0));
        avant_trap_text(what);
      }
    }
    __atomic_store_n(&pool_started, 1, __ATOMIC_RELEASE);
    AVANT_CHAOS_POINT(2);
    pthread_mutex_unlock(&pool_mu);
    AVANT_CHAOS_POINT(15);
    pthread_detach(th0);
  }
  for (i = 1; i < n; i++) {
    pthread_t th;
    int err;
    AVANT_CHAOS_POINT(14);
    err = pthread_create(&th, NULL, worker_main, NULL);
    if (err != 0) {
      /* The system starts no more threads now. At least one worker is
       * already started, so the pool goes on with what started. */
      AVANT_CHAOS_POINT(0);
      avant_gc_lock(&pool_mu);
      AVANT_CHAOS_POINT(1);
      pool_threads -= n - i;
      pool_starting -= n - i;
      pool_kick();
      AVANT_CHAOS_POINT(2);
      pthread_mutex_unlock(&pool_mu);
      break;
    }
    AVANT_CHAOS_POINT(15);
    pthread_detach(th);
  }
}

/* After a trap returned to a recovery point: every gate the code below
 * it still held is poisoned and given up, and its pins and holds end
 * (the collector's state is the entry's again); a hold's end may
 * collect: the frames are the entry's, and nothing of the code below is
 * held. */
static void recover_end(AvantRecover *rec) {
  int i;
  /* First the region depth: a no-GC region C opened below the recovery
   * point is left (its leave was skipped), or the thread would run every
   * later task inside it, never stopping for another thread's collection,
   * which then waited for good; a hold's end below may collect. */
  avant_gc_nogc_restore(rec->nogc);
  for (i = g_held_n; i > rec->held; i--) {
    gate_dead(held_at(i - 1));
  }
  g_held_n = rec->held;
  while (g_pin_n > rec->pins) {
    g_pin_n--;
    avant_unpin(g_pins[g_pin_n]);
  }
  avant_blocking_release(rec->bpins);
  while (g_hold_n > rec->holds) {
    avant_task_hold_end();
  }
  avant_gc_hold_restore(rec->gc_hold);
}

/* A recovery point around one call C makes of an Avant function through
 * its callback thunk, on any thread: std.http's server runs each
 * handler's dispatch in one, so a trap in a handler fails that request
 * and the server goes on. fn's thunk brackets its own call as a C
 * callback (in a program that imports std.http, as in one that spawns:
 * lower_ffi.av), so the depth the trap must find is one more than here;
 * a trap inside a C callback the handler made finds a deeper one and
 * stays the process's, as do the runtime's own stops. A recovery point
 * already set (a server serving inside a spawned task) is kept and set
 * back. Returns 0 when fn returned, 1 when it trapped: the trap is told
 * on stderr, as a task's is, and what it held is given back as at a
 * task's end (recover_end). The normal path pays the light jump buffer's
 * save and a few thread-local stores. */
int avant_task_recover_call(int32_t (*fn)(void *, void *), void *a, void *b) {
  AvantRecover rec;
  AvantRecover *outer = g_recover;
  rec.top = avant_gc_top;
  rec.held = g_held_n;
  rec.cb = g_cb_depth + 1;
  rec.pins = g_pin_n;
  rec.bpins = g_bpin_n;
  rec.holds = g_hold_n;
  rec.gc_hold = avant_gc_hold_depth();
  rec.nogc = avant_gc_nogc_depth();
  rec.arr_holds = avant_array_hold_depth();
  rec.hash_probes = avant_hash_probe_depth();
  rec.freeze_vis = avant_freeze_visit_depth();
  rec.what = NULL;
  rec.site = NULL;
  rec.is_light = 1;
  g_recover = &rec;
  if (__builtin_setjmp(rec.light) == 0) {
    (void)fn(a, b);
    g_recover = outer;
    return 0;
  }
  g_recover = outer;
  recover_end(&rec);
  g_cb_depth = rec.cb - 1;
  free(rec.what);
  free(rec.site);
  return 1;
}

/* The task's C record, once it is done and no join waits on it. */
static void task_free(AvantTask *t) {
  pthread_cond_destroy(&t->done_cv);
  free(t);
}

/* The task t is done (pool_mu held, the thread running: the handle is
 * read from its root and written): its block ended and so did every
 * task it spawned. Its handle's task word is cleared (the handle holds
 * the value and the trap, so every join from now on returns at once),
 * the handle's root is dropped, every join waiting on it wakes (a
 * handle may be joined twice), and what spawned it counts down in
 * turn; the parent's record outlives this call, since the parent is not
 * done before it. The record is freed here when no join waits on it,
 * else by the last join to wake (avant_join): a task that is never
 * joined is freed at its end. */
static void task_end(AvantTask *t) {
  while (t) {
    AvantTask *up;
    ParDone *par;
    AvantJoinHandle *hd;
    if (--t->pending > 0) {
      return;
    }
    up = t->parent;
    par = t->parent_par;
    AVANT_CHAOS_POINT(14);
    t->done = 1;
    pool_moves++;
    hd = (AvantJoinHandle *)t->hroot.obj;
    hd->task = NULL;
    avant_gc_task_root_drop(&t->hroot);
    AVANT_CHAOS_POINT(15);
    AVANT_CHAOS_POINT(10);
    pthread_cond_broadcast(&t->done_cv);
    AVANT_CHAOS_POINT(11);
    if (t->waiters == 0) {
      task_free(t);
    }
    if (par) {
      if (--par->remaining == 0) {
        AVANT_CHAOS_POINT(10);
        pthread_cond_signal(&par->cv);
        AVANT_CHAOS_POINT(11);
      }
      return;
    }
    t = up;
  }
}

/* A .parallel body is done (pool_mu held). */
static void par_end(ParDone *par) {
  pool_moves++;
  if (--par->remaining == 0) {
    AVANT_CHAOS_POINT(10);
    pthread_cond_signal(&par->cv);
    AVANT_CHAOS_POINT(11);
  }
}

/* A trap ended t's block (the thread running, back at the task's
 * entry): its text and site go into the handle as heap Strings, which
 * every join of it reads, and the C copies the trap made are freed. The
 * copies allocate: the first is a handle across the second, and the
 * handle is read from its root after both. */
static void task_keep_trap(AvantTask *t, char *what, char *site) {
  char *w;
  char *s;
  AvantJoinHandle *hd;
  AVANT_GC_SCOPE(1);
  w = avant_c_str(what ? what : (char *)"");
  AVANT_GC_ROOT(0, &w);
  s = avant_c_str(site ? site : (char *)"");
  hd = (AvantJoinHandle *)t->hroot.obj;
  avant_barrier(hd);
  hd->what = w;
  hd->site = s;
  free(what);
  free(site);
}

/* A spawned block, on a worker or in place under a nested join: running
 * on entry, native on return. The record is read from its root, which a
 * collection rewrites when the record moves (t->arg is its address at
 * spawn). gc-lint: holds nothing (the task is C memory, and the record
 * and the handle are read from their roots after every call that may
 * collect). */
static void run_task(AvantTask *t) {
  AvantRecover rec;
  AvantRecover *outer = g_recover;
  AvantTask *outer_task = cur_task;
  ParDone *outer_par = cur_par;
  rec.top = avant_gc_top;
  rec.held = g_held_n;
  rec.cb = g_cb_depth;
  rec.pins = g_pin_n;
  rec.bpins = g_bpin_n;
  rec.holds = g_hold_n;
  rec.gc_hold = avant_gc_hold_depth();
  rec.nogc = avant_gc_nogc_depth();
  rec.arr_holds = avant_array_hold_depth();
  rec.hash_probes = avant_hash_probe_depth();
  rec.freeze_vis = avant_freeze_visit_depth();
  rec.what = NULL;
  rec.site = NULL;
  rec.is_light = 0;
  g_recover = &rec;
  cur_task = t;
  cur_par = NULL;
  if (_setjmp(rec.jb) == 0) {
    (void)t->fn(t->arg ? t->root.obj : NULL);
    g_recover = outer;
  } else {
    /* The block trapped (avant_task_trapped): the task ends here. */
    g_recover = outer;
    recover_end(&rec);
    g_cb_depth = rec.cb;
    task_keep_trap(t, rec.what, rec.site);
    if (t->fail && t->arg) {
      t->fail(t->root.obj);
    }
  }
  cur_task = outer_task;
  cur_par = outer_par;
  /* The record is the task's until its function returns; from
   * here it lives only as long as something else names it. The task's
   * end writes its handle, so it runs before the thread turns native. */
  if (t->arg) {
    avant_gc_task_root_drop(&t->root);
  }
  AVANT_CHAOS_POINT(0);
  avant_gc_lock(&pool_mu);
  AVANT_CHAOS_POINT(1);
  task_end(t);
  AVANT_CHAOS_POINT(2);
  pthread_mutex_unlock(&pool_mu);
  AVANT_CHAOS_POINT(2);
  AVANT_CHAOS_POINT(12);
  avant_gc_native_begin();
}

/* One .parallel body, on a worker or in place: running on entry, native
 * on return. A trap in the body ends that body only (a light recovery
 * point): it is told when it happens, its result stays zero, and the
 * .parallel traps in its caller once every body has ended
 * (avant_parallel_trap). */
static void run_par(Job *job) {
  avant_par_fn fn = (avant_par_fn)job->fn;
  ParDone *par = job->par;
  AvantRecover rec;
  AvantRecover *outer = g_recover;
  AvantTask *outer_task = cur_task;
  ParDone *outer_par = cur_par;
  int trapped = 0;
  rec.top = avant_gc_top;
  rec.held = g_held_n;
  rec.cb = g_cb_depth;
  rec.pins = g_pin_n;
  rec.bpins = g_bpin_n;
  rec.holds = g_hold_n;
  rec.gc_hold = avant_gc_hold_depth();
  rec.nogc = avant_gc_nogc_depth();
  rec.arr_holds = avant_array_hold_depth();
  rec.hash_probes = avant_hash_probe_depth();
  rec.freeze_vis = avant_freeze_visit_depth();
  rec.what = NULL;
  rec.site = NULL;
  rec.is_light = 1;
  g_recover = &rec;
  cur_task = NULL;
  cur_par = par;
  if (__builtin_setjmp(rec.light) == 0) {
    fn(job->index, par->root.obj);
    g_recover = outer;
  } else {
    g_recover = outer;
    recover_end(&rec);
    g_cb_depth = rec.cb;
    trapped = 1;
  }
  cur_task = outer_task;
  cur_par = outer_par;
  AVANT_CHAOS_POINT(12);
  avant_gc_native_begin();
  AVANT_CHAOS_POINT(0);
  pthread_mutex_lock(&pool_mu);
  AVANT_CHAOS_POINT(1);
  if (trapped) {
    if (par->trapped++ == 0 || job->index < par->first) {
      free(par->what);
      free(par->site);
      par->first = job->index;
      par->what = rec.what;
      par->site = rec.site;
    } else {
      free(rec.what);
      free(rec.site);
    }
  }
  par_end(par);
  AVANT_CHAOS_POINT(2);
  pthread_mutex_unlock(&pool_mu);
  AVANT_CHAOS_POINT(2);
}

/* A worker is native between jobs (rule 2): it returns to
 * running (a safepoint while a collection is in progress) before it reads
 * the job's heap argument and calls into Avant, and is native again once
 * the task's end has written its handle (run_task).
 * gc-lint: holds nothing (the job and its task are C memory). */
static void run_job(Job *job) {
  avant_gc_native_end();
  AVANT_CHAOS_POINT(13);
  if (job->kind == 1) {
    run_task(job->task);
    free(job);
  } else {
    run_par(job);
  }
}

/* A nested join or .parallel waits on cv until done() (pool_mu held,
 * the thread running): it gives its run back first, as a gate wait
 * does, so a queued task may start, and waits for a run again after. */
static void worker_wait(pthread_cond_t *cv, int (*done)(void *), void *what) {
  if (g_pool_off) {
    /* A callback inside a blocking call: no run to give or take. */
    while (!done(what)) {
      AVANT_CHAOS_POINT(8);
      pool_cond_wait(cv, &pool_mu);
      AVANT_CHAOS_POINT(9);
    }
    return;
  }
  pool_running--;
  pool_kick();
  while (!done(what)) {
    AVANT_CHAOS_POINT(8);
    pool_cond_wait(cv, &pool_mu);
    AVANT_CHAOS_POINT(9);
  }
  pool_moves++;
  pool_resuming++;
  while (pool_running >= pool_bound) {
    AVANT_CHAOS_POINT(8);
    avant_gc_cond_wait(&resume_cv, &pool_mu);
    AVANT_CHAOS_POINT(9);
  }
  pool_resuming--;
  pool_running++;
  pool_kick();
}

/* gc-lint: holds nothing (the jobs are C memory). */
static void *worker_main(void *p) {
  PoolIdler me;
  (void)p;
  on_worker = 1;
  avant_gc_register_thread();
  avant_stack_role(AVANT_STACK_WORKER);
  /* A worker allocates young in its own young blocks;
   * until then it allocated in the non-moving mature space, because
   * the young cursor was one per process and, before the safepoint handshake,
   * a young collection on another thread could move a buffer this
   * worker was storing into. */
  /* Native while it waits for a job (rule 2): a collection never waits
   * for an idle worker. */
  AVANT_CHAOS_POINT(12);
  avant_gc_native_begin();
  /* Plain lock and wait: the thread is native here. */
  AVANT_CHAOS_POINT(0);
  pthread_mutex_lock(&pool_mu);
  AVANT_CHAOS_POINT(1);
  pool_starting--;
  cond_init_monotonic(&me.cv);
  me.next = me.prev = NULL;
  me.listed = 0;
  me.woken = 0;
  for (;;) {
    Job *job;
    struct timespec retire_at;
    int retire_set = 0;
    /* A job starts only within the bound, after the tasks back from a
     * gate wait (pool_kick). */
    while (!queue_head || pool_running >= pool_bound || pool_resuming > 0) {
      int timed_out = 0;
      pool_idle++;
      /* On top of the idle list: the next job is this worker's. */
      me.next = idle_top;
      me.prev = NULL;
      if (idle_top) {
        idle_top->prev = &me;
      }
      idle_top = &me;
      me.listed = 1;
      AVANT_CHAOS_POINT(8);
      if (pool_threads > pool_bound) {
        /* Beyond the pool's size: the wait ends at the retire time,
         * counted from when this worker went idle (a wake that finds
         * the job taken by another worker does not restart it). A step
         * of the clock only moves the retirement: a thread is started
         * again whenever a queued task needs one. */
        if (!retire_set) {
          long ms = pool_retire_limit();
          clock_gettime(CLOCK_MONOTONIC, &retire_at);
          retire_at.tv_sec += ms / 1000;
          retire_at.tv_nsec += (ms % 1000) * 1000000L;
          if (retire_at.tv_nsec >= 1000000000L) {
            retire_at.tv_sec++;
            retire_at.tv_nsec -= 1000000000L;
          }
          retire_set = 1;
        }
        timed_out = pthread_cond_timedwait(&me.cv, &pool_mu, &retire_at) == ETIMEDOUT;
      } else {
        pthread_cond_wait(&me.cv, &pool_mu);
      }
      AVANT_CHAOS_POINT(9);
      /* Woken by a job (pool_kick took it off the list), by its time,
       * or spuriously: off the list either way, and back on top if it
       * waits again. */
      idle_unlist(&me);
      if (me.woken) {
        me.woken = 0;
        pool_waking--;
      }
      pool_idle--;
      if (timed_out && pool_threads > pool_bound &&
          (!queue_head || pool_running >= pool_bound || pool_resuming > 0 || idle_top)) {
        /* No job for it all that time: it leaves the pool. A job it
         * could start now goes to the worker that went idle last (a
         * worker that times out under a steady load would otherwise
         * take it, and never be idle for the whole time); with no other
         * idle worker it takes the job itself (below), as when a signal
         * meant for it was consumed by the time-out. A task queued from
         * now on finds the count without it and starts a thread if it
         * needs one (pool_kick). */
        AVANT_CHAOS_POINT(14);
        pool_threads--;
        pool_moves++;
        AVANT_CHAOS_POINT(15);
        pool_kick();
        AVANT_CHAOS_POINT(2);
        pthread_mutex_unlock(&pool_mu);
        AVANT_CHAOS_POINT(2);
        /* Its own C buffers (no gate held, no blocking call open); the
         * thread's exit unregisters it from the collector (it is native
         * here) and frees its signal stack. */
        free(g_held_far);
        g_held_far = NULL;
        g_held_far_cap = 0;
        free(g_bpins);
        g_bpins = NULL;
        g_bpin_cap = 0;
        pthread_cond_destroy(&me.cv);
        return NULL;
      }
    }
    job = queue_head;
    unlink_job(job);
    pool_running++;
    /* Another queued job may start too, on another worker. */
    pool_kick();
    AVANT_CHAOS_POINT(2);
    pthread_mutex_unlock(&pool_mu);
    AVANT_CHAOS_POINT(2);
    run_job(job);
    AVANT_CHAOS_POINT(0);
    pthread_mutex_lock(&pool_mu);
    AVANT_CHAOS_POINT(1);
    pool_running--;
    /* A task back from a gate wait takes the run first; a queued job
     * this worker takes itself (the loop above), so no idle worker is
     * woken for it: one woken for the job this worker then took found
     * nothing, and a third worker kept being woken under a load two
     * could carry, and never retired. */
    if (pool_resuming > 0) {
      pool_kick();
    }
  }
  return NULL;
}

/* The task is C memory: it holds no reference the
 * collector must trace except arg, the capture record, which the task
 * roots (avant_gc_task_root_add, a node in the task,
 * held in place while rooted) from here until its function has returned
 * (run_task drops the root), and the handle, rooted until the task is
 * done (task_end). The record is not pinned: once
 * the generated code pinned it and the join unpinned it, so a spawn that
 * was never joined kept its record (and whatever it captured) and a pin
 * entry for the life of the process. The task itself is freed when it is
 * done and no join waits on it (task_end, avant_join): once the join
 * freed it, so a task that was never joined kept its C record for the
 * life of the process. Earlier still the task itself was a heap object
 * pinned here and never unpinned.
 *
 * The handle (AvantJoinHandle) is the generated code's, made before the
 * spawn. The first join waits; every join after the task is done
 * returns at once, the value and the trap read from the handle (future
 * semantics). Before C38 the handle was the task itself, so a second
 * join read freed memory and freed it again. */

/* A new task for fn and its record arg (rooted), with its job; not
 * queued yet. */
static AvantTask *task_new(void *fn, void *arg, void *fail) {
  AvantTask *t;
  Job *job;
  t = (AvantTask *)calloc(1, sizeof(AvantTask));
  if (!t) {
    die_task("out of memory");
  }
  t->fn = (avant_task_fn)fn;
  t->arg = arg;
  t->done = 0;
  t->pending = 1;
  t->fail = (void (*)(void *))fail;
  if (cond_init_monotonic(&t->done_cv) != 0) {
    die_task("task cond");
  }
  if (arg) {
    avant_gc_task_root_add(&t->root, arg);
  }
  job = (Job *)calloc(1, sizeof(Job));
  if (!job) {
    die_task("out of memory");
  }
  job->kind = 1;
  job->task = t;
  t->job = job;
  return t;
}

/* Queues t's job (pool_mu held). A task spawned inside a task, or
 * inside a .parallel body, counts in it until it ends (structured
 * completion). */
static void task_queue(AvantTask *t) {
  if (cur_task) {
    t->parent = cur_task;
    cur_task->pending++;
  } else if (cur_par) {
    t->parent_par = cur_par;
    cur_par->remaining++;
  }
  enqueue(t->job);
}

/* A spawn: handle is the generated code's (the task word, the trap's
 * two words, then the value's slot), returned once queued; fail, when
 * not null, is the block's end on a trap (the captures' thaw and the
 * captured channels' close), called with the record on the worker after
 * the trap returned to the task's entry. The handle is rooted from here
 * until the task is done, so a dropped handle still takes the value;
 * it is read from its root after the calls that may collect. */
void *avant_spawn_h(void *fn, void *arg, void *fail, void *handle) {
  AvantTask *t;
  AvantJoinHandle *hd;
  {
    AVANT_GC_SCOPE(2);
    AVANT_GC_ROOT(0, &arg);
    AVANT_GC_ROOT(1, &handle);
    ensure_pool();
  }
  t = task_new(fn, arg, fail);
  avant_gc_task_root_add(&t->hroot, handle);
  AVANT_CHAOS_POINT(0);
  avant_gc_lock(&pool_mu);
  AVANT_CHAOS_POINT(1);
  hd = (AvantJoinHandle *)t->hroot.obj;
  hd->task = t;
  task_queue(t);
  AVANT_CHAOS_POINT(2);
  pthread_mutex_unlock(&pool_mu);
  AVANT_CHAOS_POINT(2);
  return hd;
}

/* The handle of the task this thread runs: where the block stores its
 * value. */
void *avant_task_handle(void) {
  return cur_task ? cur_task->hroot.obj : NULL;
}

static int task_done(void *p) {
  return ((AvantTask *)p)->done;
}

/* A join of t ends its wait (pool_mu held): the last join to wake on a
 * task that is done frees it. */
static void join_woke(AvantTask *t) {
  if (--t->waiters == 0 && t->done) {
    task_free(t);
  }
}

/* A join on a pool worker (a task joining a task it spawned): the joined
 * task, if no worker took it yet, runs here, in place; else the worker
 * waits for it, giving its run back (worker_wait). pool_mu held, the
 * thread running; hd is rooted by the caller and read again after each
 * call that may collect. gc-lint: holds nothing (hd is the caller's
 * root, read through it). */
static void join_on_worker(AvantJoinHandle **hdp) {
  for (;;) {
    AvantTask *t = (*hdp)->task;
    if (!t) {
      return;
    }
    if (t->job && t->job->queued) {
      Job *job = t->job;
      unlink_job(job);
      AVANT_CHAOS_POINT(2);
      pthread_mutex_unlock(&pool_mu);
      AVANT_CHAOS_POINT(2);
      run_task(t);
      free(job);
      avant_gc_native_end();
      AVANT_CHAOS_POINT(13);
      AVANT_CHAOS_POINT(0);
      avant_gc_lock(&pool_mu);
      AVANT_CHAOS_POINT(1);
      continue;
    }
    t->waiters++;
    worker_wait(&t->done_cv, task_done, t);
    join_woke(t);
  }
}

/* Waits until the handle's task is done; the value and the trap are then
 * the handle's (avant_join_what, avant_join_site). Returns 0 (an Avant
 * Int, as the call table has it). */
avant_int avant_join(void *handle) {
  AvantJoinHandle *hd = (AvantJoinHandle *)handle;
  AvantTask *t;
  if (!hd) {
    return 0;
  }
  /* The wait is native (rule 2): other threads collect
   * meanwhile and may move the handle, which this function holds in a
   * handle scope (RC1) and reads only while running (it was pinned before
   * the safepoint handshake, because other threads collected without
   * stopping this one). */
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &hd);
  AVANT_CHAOS_POINT(0);
  avant_gc_lock(&pool_mu);
  AVANT_CHAOS_POINT(1);
  if (on_worker) {
    join_on_worker(&hd);
  }
  /* hd->task is read again after each wait: the task's end clears it,
   * and the task is then freed by the last join that waited on it. */
  while ((t = hd->task) != NULL) {
    t->waiters++;
    AVANT_CHAOS_POINT(8);
    pool_cond_wait(&t->done_cv, &pool_mu);
    AVANT_CHAOS_POINT(9);
    join_woke(t);
  }
  AVANT_CHAOS_POINT(2);
  pthread_mutex_unlock(&pool_mu);
  AVANT_CHAOS_POINT(2);
  return 0;
}

char *avant_join_what(void *handle) {
  return handle ? ((AvantJoinHandle *)handle)->what : NULL;
}

char *avant_join_site(void *handle) {
  char *s = handle ? ((AvantJoinHandle *)handle)->site : NULL;
  return s ? s : AVANT_STR_EMPTY;
}

static int par_done(void *p) {
  return ((ParDone *)p)->remaining == 0;
}

/* The trap a .parallel's bodies left, kept for avant_parallel_trap,
 * which the generated code calls right after avant_parallel_for and the
 * thaw of what the call froze. */
static __thread int g_par_trapped;
static __thread int g_par_n;
static __thread char *g_par_what;
static __thread char *g_par_site;

/* Runs fn on each index in 0..n on the pool and returns once every body
 * (and every task a body spawned) has ended: 0, or the number of bodies
 * that trapped. On a pool worker (a .parallel inside a task or a body),
 * the bodies still queued run here, in place, and the call waits for the
 * others giving its run back. */
int32_t avant_parallel_for(avant_int n, void *fn, void *ctx) {
  ParDone done;
  Job *jobs;
  int32_t i;
  int32_t trapped;
  if (n <= 0) {
    return 0;
  }
  {
    AVANT_GC_SCOPE(1);
    AVANT_GC_ROOT(0, &ctx);
    ensure_pool();
  }
  /* The context is rooted before the first call that may collect (RC1;
   * pool_mu's lock may wait natively), and read from the root after
   * it (the generated code does not pin it). */
  avant_gc_task_root_add(&done.root, ctx);
  if (cond_init_monotonic(&done.cv) != 0) {
    die_task("parallel cond");
  }
  /* n is an Array's size, within the ceiling. */
  done.remaining = (int32_t)n;
  done.trapped = 0;
  done.first = 0;
  done.what = NULL;
  done.site = NULL;
  /* One block for every body's job, the call's to free. */
  jobs = (Job *)calloc((size_t)n, sizeof(Job));
  if (!jobs) {
    die_task("out of memory");
  }
  AVANT_CHAOS_POINT(0);
  avant_gc_lock(&pool_mu);
  AVANT_CHAOS_POINT(1);
  for (i = 0; i < n; i++) {
    Job *job = &jobs[i];
    job->kind = 2;
    job->index = i;
    job->fn = fn;
    job->arg = NULL;
    job->par = &done;
    job->owned = 1;
    enqueue_one(job);
  }
  pool_kick();
  if (on_worker) {
    /* The bodies no worker took yet run here, last first (the others
     * start from the queue's head). */
    for (i = (int32_t)n - 1; i >= 0; i--) {
      if (jobs[i].queued) {
        unlink_job(&jobs[i]);
        AVANT_CHAOS_POINT(2);
        pthread_mutex_unlock(&pool_mu);
        AVANT_CHAOS_POINT(2);
        run_par(&jobs[i]);
        avant_gc_native_end();
        AVANT_CHAOS_POINT(13);
        AVANT_CHAOS_POINT(0);
        avant_gc_lock(&pool_mu);
        AVANT_CHAOS_POINT(1);
      }
    }
    worker_wait(&done.cv, par_done, &done);
  } else {
    while (done.remaining > 0) {
      AVANT_CHAOS_POINT(8);
      pool_cond_wait(&done.cv, &pool_mu);
      AVANT_CHAOS_POINT(9);
    }
  }
  AVANT_CHAOS_POINT(2);
  pthread_mutex_unlock(&pool_mu);
  AVANT_CHAOS_POINT(2);
  pthread_cond_destroy(&done.cv);
  avant_gc_task_root_drop(&done.root);
  free(jobs);
  trapped = done.trapped;
  if (trapped) {
    g_par_trapped = trapped;
    g_par_n = (int)n;
    g_par_what = done.what;
    g_par_site = done.site;
  }
  return trapped;
}

/* After a .parallel whose bodies trapped, and after its thaw: the
 * .parallel traps in its caller (in a task, that ends the task; on the
 * main thread, the program), naming how many bodies trapped and the trap
 * of the first of them by index (each was told on stderr when it
 * happened). */
void avant_parallel_trap(void) {
  char msg[1024];
  char *what = g_par_what;
  char *site = g_par_site;
  if (site && *site) {
    snprintf(msg, sizeof msg, ".parallel: %d of %d bodies trapped; the first: %s at %s", g_par_trapped, g_par_n,
             what ? what : "", site);
  } else {
    snprintf(msg, sizeof msg, ".parallel: %d of %d bodies trapped; the first: %s", g_par_trapped, g_par_n,
             what ? what : "");
  }
  g_par_what = NULL;
  g_par_site = NULL;
  g_par_trapped = 0;
  free(what);
  free(site);
  avant_trap_text(msg);
}

/* The gates under std.sync's Channel and Mutex. A gate is a word in its
 * object (the `gate` field), and the gate functions take the object and
 * the word's byte offset in it, so the word's address w is computed in
 * the call. The word is the gate's number (avant_gate_new) shifted left
 * by four, and four bits: GATE_LOCKED, the lock; GATE_LWAIT and
 * GATE_CWAIT, set while a thread may be parked for the lock or in a wait
 * on the gate, whose parking state is then an entry of a table of
 * GATE_BUCKETS buckets keyed by the number; and GATE_POISON (below).
 *
 * The lock is always the word's bit, parked threads or not: a lock is a
 * compare-and-swap that sets it, an unlock one that clears it; only an
 * unlock that finds GATE_LWAIT goes on to the bucket, to wake one parked
 * locker, and only a signal or broadcast that finds GATE_CWAIT does. So
 * a gate allocates nothing and nothing has to be freed when its object
 * dies: a program that makes a million channels holds flat memory, and
 * the spare lists hold at most as many entries as gates were parked on at
 * once.
 *
 * A thread that finds the gate locked spins first, for a short bounded
 * time (gate_spin_lock), and takes the lock as soon as the word shows it
 * free, whatever its waiter bits; only then does it park: under the
 * bucket's mutex it sets GATE_LWAIT while the word is still locked (so the
 * unlock that frees it comes to the bucket), counts itself in the entry
 * and waits on the entry's lock_cv. A wait (avant_gate_wait, a
 * condition's wait: the caller holds the lock) spins too
 * (gate_wait_spin): it gives the lock up, watches the word until another
 * thread has locked and unlocked it, takes the lock again and returns, as
 * a condition's wait may without a signal; after GATE_WAIT_SPINS such
 * returns in one wait loop it parks on cond_cv, counted in the entry,
 * after setting GATE_CWAIT and giving up the lock under the bucket's
 * mutex. This is the form of Rust's futex mutex and of glibc's adaptive
 * mutex, with the parking place out of the word, since the word moves
 * with its object.
 *
 * The word's address is valid only while the calling thread runs: the
 * object may move at a collection, which can run while a thread waits
 * natively. So a function that parks keeps the object in a handle scope
 * (AVANT_GC_ROOT) and computes the word's address again after each
 * native wait; a spinner runs throughout (it stops spinning when a
 * collection is requested), so its address stays valid.
 *
 * A parked thread waits natively (rule 2): the lock's holder runs Avant
 * code (a Mutex.with block, a channel operation) and may stop at a
 * safepoint. A bucket's mutex is held only inside these functions and
 * never across a safepoint, so it is a plain lock (a short lock whose
 * holder never stops while holding it may be); a native wait releases it,
 * and so does the return from native while a collection runs
 * (native_end_holding). The two bits are set and cleared only under the
 * bucket's mutex: each is cleared, and the entry given back, by the
 * thread that finds no thread counted for it (gate_settle). */
#define GATE_BUCKETS 1024
#define GATE_LOCKED 1ull
#define GATE_LWAIT 2ull
/* A task trapped while holding the gate (a Mutex held in `with`):
 * poisoned, for good. A poisoned word never takes the fast lock, so only
 * the slow path reads it. */
#define GATE_POISON 4ull
#define GATE_CWAIT 8ull
#define GATE_BITS 15ull

typedef struct GateEnt {
  uint64_t id;
  /* The holder's task trapped (gate_dead, which cannot reach the word:
   * its address may have moved): the word still says locked, and the next
   * thread that finds it so under the bucket's mutex takes the lock as
   * its own and poisons the word. */
  int dead;
  int lock_waiters;
  int cond_waiters;
  pthread_cond_t lock_cv;
  pthread_cond_t cond_cv;
  struct GateEnt *next;
} GateEnt;

typedef struct {
  pthread_mutex_t mu;
  GateEnt *live;
  GateEnt *spare;
} __attribute__((aligned(64))) GateBucket;

static GateBucket gate_buckets[GATE_BUCKETS];
static uint64_t gate_next;
static pthread_once_t gate_once = PTHREAD_ONCE_INIT;

static void gate_init(void) {
  int i;
  for (i = 0; i < GATE_BUCKETS; i++) {
    if (pthread_mutex_init(&gate_buckets[i].mu, NULL) != 0) {
      die_task("gate mutex");
    }
  }
}

static inline uint64_t *gate_word(void *obj, uint64_t off) {
  return (uint64_t *)((char *)obj + off);
}

/* id is a word without its bits. */
static GateBucket *gate_bucket(uint64_t id) {
  return &gate_buckets[((id >> 4) * 0x9E3779B97F4A7C15ull) >> 54];
}

static GateEnt *gate_find(GateBucket *b, uint64_t id) {
  GateEnt *e;
  for (e = b->live; e; e = e->next) {
    if (e->id == id) {
      return e;
    }
  }
  return NULL;
}

/* The gate's entry, made when it has none (b->mu held). */
static GateEnt *gate_entry(GateBucket *b, uint64_t id) {
  GateEnt *e = gate_find(b, id);
  if (e) {
    return e;
  }
  e = b->spare;
  if (e) {
    b->spare = e->next;
  } else {
    e = (GateEnt *)calloc(1, sizeof(GateEnt));
    if (!e) {
      die_task("out of memory");
    }
    if (cond_init_monotonic(&e->lock_cv) != 0 || cond_init_monotonic(&e->cond_cv) != 0) {
      die_task("gate cond");
    }
  }
  e->id = id;
  e->dead = 0;
  e->lock_waiters = 0;
  e->cond_waiters = 0;
  e->next = b->live;
  b->live = e;
  return e;
}

/* The word's waiter bits follow the entry's counts, and an entry no
 * thread is counted in goes back (b->mu held, the caller running, so w is
 * valid). A dead entry stays: it holds the trapped holder's lock. */
static void gate_settle(GateBucket *b, GateEnt *e, uint64_t *w) {
  GateEnt **p;
  uint64_t clear = (e->lock_waiters > 0 ? 0 : GATE_LWAIT) | (e->cond_waiters > 0 ? 0 : GATE_CWAIT);
  if (clear) {
    AVANT_CHAOS_POINT(6);
    __atomic_fetch_and(w, ~clear, __ATOMIC_RELAXED);
    AVANT_CHAOS_POINT(7);
  }
  if (e->lock_waiters > 0 || e->cond_waiters > 0 || e->dead) {
    return;
  }
  p = &b->live;
  while (*p != e) {
    p = &(*p)->next;
  }
  *p = e->next;
  e->next = b->spare;
  b->spare = e;
}

/* Spinning before a park: a bounded time, GATE_SPIN_TICKS of the
 * time-stamp counter (about 2 to 4 microseconds), with the CPU's pause
 * instruction between reads. Most waits in a channel's send or recv, or
 * for a Mutex's short `with`, end within that time, and a park costs a
 * condition wait, kernel calls and a context switch on each side, and the
 * pool's lock twice. Nothing spins when the process may use one CPU only
 * (the holder cannot run meanwhile). Where there is no time-stamp counter
 * the bound is a count of reads. */
#if defined(__x86_64__) || defined(__i386__)
#define GATE_SPIN_TICKS 48000u
#define GATE_WAIT_SPIN_TICKS 8000u
static inline uint64_t gate_spin_now(void) {
  return __builtin_ia32_rdtsc();
}
static inline void gate_spin_pause(void) {
  __builtin_ia32_pause();
}
#else
#define GATE_SPIN_TICKS 8000u
#define GATE_WAIT_SPIN_TICKS 2000u
static __thread uint64_t gate_spin_count;
static inline uint64_t gate_spin_now(void) {
  return ++gate_spin_count;
}
static inline void gate_spin_pause(void) {
  __asm__ __volatile__("" ::: "memory");
}
#endif

/* 1 when spinning may help: the process may use more than one CPU (read
 * once; 0 until read). */
static int gate_spin_state;

static int gate_may_spin(void) {
  int s = __atomic_load_n(&gate_spin_state, __ATOMIC_RELAXED);
  if (__builtin_expect(s == 0, 0)) {
    s = avant_usable_cpus() > 1 ? 1 : 2;
    __atomic_store_n(&gate_spin_state, s, __ATOMIC_RELAXED);
  }
  return s == 1;
}

static inline int gate_spin_over_ticks(uint64_t start, uint64_t ticks) {
  return atomic_load_explicit(&avant_gc_requested, memory_order_relaxed) ||
         gate_spin_now() - start > ticks;
}

static inline int gate_spin_over(uint64_t start) {
  return gate_spin_over_ticks(start, GATE_SPIN_TICKS);
}

/* The uncontended lock: one compare-and-swap on a word neither locked nor
 * poisoned (whatever its waiter bits). */
static inline int gate_try(uint64_t *w) {
  uint64_t v = __atomic_load_n(w, __ATOMIC_RELAXED);
  int ok;
  AVANT_CHAOS_POINT(6);
  ok = !(v & (GATE_LOCKED | GATE_POISON)) &&
       __atomic_compare_exchange_n(w, &v, v | GATE_LOCKED, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
  AVANT_CHAOS_POINT(7);
  return ok;
}

/* Spins for the lock of the gate at w (the caller running): 1 when it
 * took it, 0 when the slow path must go on (the gate is poisoned, a
 * collection is requested, or the time is up). */
static int gate_spin_lock(uint64_t *w) {
  uint64_t start;
  unsigned backoff = 1;
  if (!gate_may_spin()) {
    return 0;
  }
  start = gate_spin_now();
  for (;;) {
    uint64_t v = __atomic_load_n(w, __ATOMIC_RELAXED);
    if (v & GATE_POISON) {
      return 0;
    }
    if (!(v & GATE_LOCKED)) {
      AVANT_CHAOS_POINT(6);
      if (__atomic_compare_exchange_n(w, &v, v | GATE_LOCKED, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        AVANT_CHAOS_POINT(7);
        return 1;
      }
      backoff = 1;
      continue;
    }
    if (gate_spin_over(start)) {
      return 0;
    }
    for (unsigned k = 0; k < backoff; k++) {
      gate_spin_pause();
    }
    if (backoff < 32) {
      backoff <<= 1;
    }
  }
}

uint64_t avant_gate_new(void) {
  pthread_once(&gate_once, gate_init);
  uint64_t id;
  AVANT_CHAOS_POINT(14);
  id = __atomic_add_fetch(&gate_next, 1, __ATOMIC_RELAXED) << 4;
  AVANT_CHAOS_POINT(15);
  return id;
}

/* The lock past the fast path, without noting it held (the caller does):
 * spins, then parks until it takes it; 1 when the gate is poisoned. *objp
 * is the object, rooted by the caller (it is read again after each native
 * wait). A task that parked here (or in a gate's wait before it) gets a run
 * again (pool_resume) before it tries the lock again, so it never holds the
 * lock while it waits for a run: the tasks that park behind a lock wait
 * for a holder that runs. */
static int gate_lock_park(void **objp, uint64_t off) {
  for (;;) {
    pool_resume();
    uint64_t *w = gate_word(*objp, off);
    uint64_t v;
    uint64_t id;
    GateBucket *b;
    GateEnt *e;
    if (gate_spin_lock(w)) {
      return 0;
    }
    v = __atomic_load_n(w, __ATOMIC_RELAXED);
    id = v & ~GATE_BITS;
    b = gate_bucket(id);
    AVANT_CHAOS_POINT(3);
    pthread_mutex_lock(&b->mu);
    AVANT_CHAOS_POINT(4);
    v = __atomic_load_n(w, __ATOMIC_RELAXED);
    if (!(v & GATE_LOCKED)) {
      /* Free (poisoned or not: the poison is the word's, for good). */
      AVANT_CHAOS_POINT(6);
      if (__atomic_compare_exchange_n(w, &v, v | GATE_LOCKED, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        AVANT_CHAOS_POINT(7);
        pthread_mutex_unlock(&b->mu);
        AVANT_CHAOS_POINT(5);
        return (v & GATE_POISON) != 0;
      }
      pthread_mutex_unlock(&b->mu);
      AVANT_CHAOS_POINT(5);
      continue;
    }
    e = gate_entry(b, id);
    if (e->dead) {
      /* Its holder's task trapped (gate_dead): the lock is this
       * thread's now, and the gate poisoned. */
      e->dead = 0;
      AVANT_CHAOS_POINT(6);
      __atomic_fetch_or(w, GATE_POISON, __ATOMIC_ACQUIRE);
      AVANT_CHAOS_POINT(7);
      gate_settle(b, e, w);
      pthread_mutex_unlock(&b->mu);
      AVANT_CHAOS_POINT(5);
      return 1;
    }
    AVANT_CHAOS_POINT(6);
    if (!(v & GATE_LWAIT) && !__atomic_compare_exchange_n(w, &v, v | GATE_LWAIT, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
      /* Unlocked meanwhile: look again. */
      gate_settle(b, e, w);
      pthread_mutex_unlock(&b->mu);
      AVANT_CHAOS_POINT(5);
      continue;
    }
    AVANT_CHAOS_POINT(7);
    /* Marked while locked: the unlock comes to the bucket and wakes a
     * locker counted here. */
    e->lock_waiters++;
    pool_block();
    AVANT_CHAOS_POINT(8);
    pool_cond_wait(&e->lock_cv, &b->mu);
    AVANT_CHAOS_POINT(9);
    e->lock_waiters--;
    gate_settle(b, e, gate_word(*objp, off));
    AVANT_CHAOS_POINT(5);
    pthread_mutex_unlock(&b->mu);
    AVANT_CHAOS_POINT(5);
  }
}

static __attribute__((noinline)) int gate_lock_slow(void *obj, uint64_t off) {
  uint64_t *w = gate_word(obj, off);
  uint64_t id;
  int poisoned;
  if (gate_spin_lock(w)) {
    held_push(__atomic_load_n(w, __ATOMIC_RELAXED) & ~GATE_BITS);
    return 0;
  }
  {
    AVANT_GC_SCOPE(1);
    AVANT_GC_ROOT(0, &obj);
    poisoned = gate_lock_park(&obj, off);
    id = __atomic_load_n(gate_word(obj, off), __ATOMIC_RELAXED) & ~GATE_BITS;
  }
  held_push(id);
  return poisoned;
}

void avant_gate_lock(void *obj, uint64_t off) {
  uint64_t *w = gate_word(obj, off);
  uint64_t v = __atomic_load_n(w, __ATOMIC_RELAXED);
  AVANT_CHAOS_POINT(6);
  if (!(v & (GATE_LOCKED | GATE_POISON)) &&
      __atomic_compare_exchange_n(w, &v, v | GATE_LOCKED, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
    AVANT_CHAOS_POINT(7);
    held_push(v & ~GATE_BITS);
    return;
  }
  (void)gate_lock_slow(obj, off);
}

int32_t avant_gate_lock_with(void *obj, uint64_t off) {
  uint64_t *w = gate_word(obj, off);
  uint64_t v = __atomic_load_n(w, __ATOMIC_RELAXED);
  AVANT_CHAOS_POINT(6);
  if (!(v & (GATE_LOCKED | GATE_POISON)) &&
      __atomic_compare_exchange_n(w, &v, v | GATE_LOCKED, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
    AVANT_CHAOS_POINT(7);
    held_push(v & ~GATE_BITS);
    return 0;
  }
  return gate_lock_slow(obj, off);
}

/* Whether the gate is poisoned (Mutex.poisoned): the word's bit, or the
 * dead entry of a gate whose holder's task trapped and that no lock took
 * yet. */
int32_t avant_gate_poisoned(void *obj, uint64_t off) {
  uint64_t *w = gate_word(obj, off);
  uint64_t v = __atomic_load_n(w, __ATOMIC_ACQUIRE);
  uint64_t id = v & ~GATE_BITS;
  GateBucket *b;
  GateEnt *e;
  int32_t r = 0;
  if (v & GATE_POISON) {
    return 1;
  }
  if (!(v & GATE_LOCKED)) {
    return 0;
  }
  b = gate_bucket(id);
  AVANT_CHAOS_POINT(3);
  pthread_mutex_lock(&b->mu);
  AVANT_CHAOS_POINT(4);
  e = gate_find(b, id);
  if ((e && e->dead) || (__atomic_load_n(w, __ATOMIC_ACQUIRE) & GATE_POISON)) {
    r = 1;
  }
  pthread_mutex_unlock(&b->mu);
  AVANT_CHAOS_POINT(5);
  return r;
}

/* Clears the poison of a gate the calling thread holds (Mutex.recover,
 * clear_poison, and a recover function's rebuild under `with`): the
 * word's bit. The caller holds the lock, so no thread takes a dead entry
 * meanwhile (the only other writer of the bit). */
void avant_gate_clear_poison(void *obj, uint64_t off) {
  AVANT_CHAOS_POINT(6);
  __atomic_fetch_and(gate_word(obj, off), ~GATE_POISON, __ATOMIC_RELAXED);
  AVANT_CHAOS_POINT(7);
}

/* The task that held the gate numbered id trapped (recover_end): its lock
 * is given up through a dead entry, which the next lock that finds the
 * word locked under the bucket's mutex takes (gate_lock_park); a parked
 * locker is woken for it, and the parked waiters too (the task's end may
 * close the channels it captured). The word itself is not read: its
 * address may have moved. */
static void gate_dead(uint64_t id) {
  GateBucket *b = gate_bucket(id);
  GateEnt *e;
  AVANT_CHAOS_POINT(3);
  pthread_mutex_lock(&b->mu);
  AVANT_CHAOS_POINT(4);
  e = gate_entry(b, id);
  e->dead = 1;
  if (e->lock_waiters > 0) {
    AVANT_CHAOS_POINT(10);
    pthread_cond_signal(&e->lock_cv);
    AVANT_CHAOS_POINT(11);
  }
  if (e->cond_waiters > 0) {
    AVANT_CHAOS_POINT(10);
    pthread_cond_broadcast(&e->cond_cv);
    AVANT_CHAOS_POINT(11);
  }
  pthread_mutex_unlock(&b->mu);
  AVANT_CHAOS_POINT(5);
}

/* The unlock of a gate with a parked locker (the caller running and holding it): the
 * lock is freed, then one parked locker is woken (a spinner may take the
 * lock first: the woken one then looks again). */
static __attribute__((noinline)) void gate_unlock_slow(uint64_t *w, uint64_t v) {
  uint64_t id;
  GateBucket *b;
  GateEnt *e;
  id = v & ~GATE_BITS;
  if (!(v & GATE_LOCKED)) {
    die_task("gate unlocked without its lock");
  }
  if (!(v & GATE_LWAIT)) {
    return;
  }
  b = gate_bucket(id);
  AVANT_CHAOS_POINT(3);
  pthread_mutex_lock(&b->mu);
  AVANT_CHAOS_POINT(4);
  e = gate_find(b, id);
  if (e) {
    if (e->lock_waiters > 0) {
      AVANT_CHAOS_POINT(10);
      pthread_cond_signal(&e->lock_cv);
      AVANT_CHAOS_POINT(11);
    } else {
      gate_settle(b, e, w);
    }
  }
  pthread_mutex_unlock(&b->mu);
  AVANT_CHAOS_POINT(5);
}

static inline void gate_release(uint64_t *w) {
  uint64_t v;
  AVANT_CHAOS_POINT(6);
  v = __atomic_fetch_and(w, ~GATE_LOCKED, __ATOMIC_RELEASE);
  AVANT_CHAOS_POINT(7);
  if (__builtin_expect((v & (GATE_LOCKED | GATE_LWAIT)) == GATE_LOCKED, 1)) {
    return;
  }
  gate_unlock_slow(w, v);
}

/* The gate whose wait loop this thread spins in, and its spins so far
 * (gate_wait_spin); a gate's unlock and a park clear it. */
#define GATE_WAIT_SPINS 2
static __thread uint64_t g_wait_gate;
static __thread int g_wait_spins;

void avant_gate_unlock(void *obj, uint64_t off) {
  held_pop();
  g_wait_gate = 0;
  gate_release(gate_word(obj, off));
}

/* A wait's spin (the caller holds the gate and runs): 1 when it gave the
 * lock up, watched the word until another thread had locked and unlocked
 * it (that thread may have changed what the caller waits for) or the time
 * was up, and took the lock again; the wait then returns, and the caller
 * tests its condition again. 0 when the wait must park: the thread spun
 * GATE_WAIT_SPINS times in this wait loop already, or the gate is
 * poisoned. */
static int gate_wait_spin(void **objp, uint64_t off) {
  uint64_t *w = gate_word(*objp, off);
  uint64_t v = __atomic_load_n(w, __ATOMIC_RELAXED);
  uint64_t id = v & ~GATE_BITS;
  uint64_t start;
  int seen = 0;
  if ((v & GATE_POISON) || !gate_may_spin()) {
    return 0;
  }
  if (g_wait_gate != id) {
    g_wait_gate = id;
    g_wait_spins = 0;
  }
  if (g_wait_spins >= GATE_WAIT_SPINS) {
    return 0;
  }
  g_wait_spins++;
  gate_release(w);
  start = gate_spin_now();
  for (;;) {
    uint64_t x = __atomic_load_n(w, __ATOMIC_RELAXED);
    if (x & GATE_LOCKED) {
      seen = 1;
    } else if (seen) {
      break;
    }
    if (gate_spin_over_ticks(start, GATE_WAIT_SPIN_TICKS)) {
      break;
    }
    gate_spin_pause();
  }
  if (!gate_try(w)) {
    (void)gate_lock_park(objp, off);
  }
  return 1;
}

void avant_gate_wait(void *obj, uint64_t off) {
  uint64_t *w;
  uint64_t v;
  uint64_t id;
  GateBucket *b;
  GateEnt *e;
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &obj);
  if (gate_wait_spin(&obj, off)) {
    return;
  }
  g_wait_gate = 0;
  w = gate_word(obj, off);
  v = __atomic_load_n(w, __ATOMIC_RELAXED);
  id = v & ~GATE_BITS;
  b = gate_bucket(id);
  AVANT_CHAOS_POINT(3);
  pthread_mutex_lock(&b->mu);
  AVANT_CHAOS_POINT(4);
  if (!(__atomic_load_n(w, __ATOMIC_RELAXED) & GATE_LOCKED)) {
    die_task("gate wait without its lock");
  }
  e = gate_entry(b, id);
  /* Queued before the lock is given up: the signal that follows a change
   * comes from a holder that took the lock after it, so it finds the bit
   * and the count. */
  AVANT_CHAOS_POINT(6);
  __atomic_fetch_or(w, GATE_CWAIT, __ATOMIC_RELAXED);
  AVANT_CHAOS_POINT(7);
  e->cond_waiters++;
  AVANT_CHAOS_POINT(6);
  __atomic_fetch_and(w, ~GATE_LOCKED, __ATOMIC_RELEASE);
  AVANT_CHAOS_POINT(7);
  if (e->lock_waiters > 0) {
    AVANT_CHAOS_POINT(10);
    pthread_cond_signal(&e->lock_cv);
    AVANT_CHAOS_POINT(11);
  }
  pool_block();
  AVANT_CHAOS_POINT(8);
  pool_cond_wait(&e->cond_cv, &b->mu);
  AVANT_CHAOS_POINT(9);
  e->cond_waiters--;
  gate_settle(b, e, gate_word(obj, off));
  AVANT_CHAOS_POINT(5);
  pthread_mutex_unlock(&b->mu);
  AVANT_CHAOS_POINT(5);
  /* A run first, then the lock again: the lock is never held while its
   * taker waits for a run (gate_lock_park). A poisoned gate's waiter is
   * not told here: the next `with` is. */
  pool_resume();
  if (!gate_try(gate_word(obj, off))) {
    (void)gate_lock_park(&obj, off);
  }
}

int32_t avant_gate_wait_timeout(void *obj, uint64_t off, int64_t ms) {
  uint64_t *w;
  uint64_t v;
  uint64_t id;
  GateBucket *b;
  GateEnt *e;
  struct timespec ts;
  int rc;
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &obj);
  if (ms <= 0) {
    return 0;
  }
  w = gate_word(obj, off);
  v = __atomic_load_n(w, __ATOMIC_RELAXED);
  id = v & ~GATE_BITS;
  b = gate_bucket(id);
  pthread_mutex_lock(&b->mu);
  if (!(__atomic_load_n(w, __ATOMIC_RELAXED) & GATE_LOCKED)) {
    die_task("gate wait without its lock");
  }
  e = gate_entry(b, id);
  __atomic_fetch_or(w, GATE_CWAIT, __ATOMIC_RELAXED);
  e->cond_waiters++;
  __atomic_fetch_and(w, ~GATE_LOCKED, __ATOMIC_RELEASE);
  if (e->lock_waiters > 0) {
    pthread_cond_signal(&e->lock_cv);
  }
  if (ms > 3153600000000LL) {
    ms = 3153600000000LL;
  }
  clock_gettime(CLOCK_MONOTONIC, &ts);
  ts.tv_sec += (time_t)(ms / 1000);
  ts.tv_nsec += (long)((ms % 1000) * 1000000L);
  if (ts.tv_nsec >= 1000000000L) {
    ts.tv_sec += 1;
    ts.tv_nsec -= 1000000000L;
  }
  pool_block_as(1);
  rc = avant_gc_cond_timedwait(&e->cond_cv, &b->mu, &ts);
  e->cond_waiters--;
  gate_settle(b, e, gate_word(obj, off));
  pthread_mutex_unlock(&b->mu);
  pool_resume();
  if (!gate_try(gate_word(obj, off))) {
    (void)gate_lock_park(&obj, off);
  }
  return rc == ETIMEDOUT ? 0 : 1;
}

/* Parked waiters exist only while GATE_CWAIT is set; the caller holds
 * the gate's lock, so a waiter counted itself and set the bit before this
 * call (it held the lock while it did). A thread that signals has changed
 * what waiters wait for: its own next wait loop spins afresh. */
static void gate_wake(uint64_t *w, int all) {
  uint64_t v = __atomic_load_n(w, __ATOMIC_RELAXED);
  GateBucket *b;
  GateEnt *e;
  g_wait_gate = 0;
  if (!(v & GATE_CWAIT)) {
    return;
  }
  v &= ~GATE_BITS;
  b = gate_bucket(v);
  AVANT_CHAOS_POINT(3);
  pthread_mutex_lock(&b->mu);
  AVANT_CHAOS_POINT(4);
  e = gate_find(b, v);
  if (e && e->cond_waiters > 0) {
    AVANT_CHAOS_POINT(10);
    if (all) {
      pthread_cond_broadcast(&e->cond_cv);
    } else {
      pthread_cond_signal(&e->cond_cv);
    }
    AVANT_CHAOS_POINT(11);
  }
  pthread_mutex_unlock(&b->mu);
  AVANT_CHAOS_POINT(5);
}

void avant_gate_signal(void *obj, uint64_t off) {
  gate_wake(gate_word(obj, off), 0);
}

void avant_gate_broadcast(void *obj, uint64_t off) {
  gate_wake(gate_word(obj, off), 1);
}

/* The 64-bit monotonic clock: now_ms and now_us
 * are Int readings that do not wrap. */
int64_t avant_clock_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int64_t avant_clock_us(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

void *avant_callback_ptr(void *obj) {
  return obj;
}

void *avant_callback_from_ptr(void *p) {
  if (!p) {
    avant_trap_c_null_at("sync.Callback.from_ptr", -1);
  }
  if (!avant_gc_is_pinned(p)) {
    avant_trap_text("sync.Callback.from_ptr: callback has been closed or is invalid");
  }
  return p;
}

/* ---- Lock-free bounded MPMC ring coordinator for buffered Channel(T) ----
 * Vyukov 2-phase per-slot sequence protocol with cache-line-separated head and
 * tail counters and global wait-buckets (not_full / not_empty condvars). Ring
 * metadata lives inside a GC-managed Buf (zero C-heap allocation, zero
 * finalizer) and elements live in the Avant-side GC-traced Array(T?). */
#define RING_CLOSED_BIT ((uint64_t)1 << 63)
#define RING_POS_MASK   (RING_CLOSED_BIT - 1)
#define RING_SPIN_ITERS 4096
#define RING_BUCKETS    256

typedef struct {
  uint8_t *data;
  int32_t size;
  int32_t cap;
} AvantRingBuf;

typedef struct {
  uint64_t id;
  int64_t cap;
  uint32_t send_waiters;
  uint32_t recv_waiters;
  uint64_t pad0[5];
  uint64_t tail;
  uint64_t pad1[7];
  uint64_t head;
  uint64_t pad2[7];
  uint64_t seq[];
} AvantRing;

_Static_assert(sizeof(AvantRing) == 192, "AvantRing header size must be 192");

typedef struct {
  pthread_mutex_t mu;
  pthread_cond_t not_full;
  pthread_cond_t not_empty;
} RingBucket;

static RingBucket ring_buckets[RING_BUCKETS];
static pthread_once_t ring_buckets_once = PTHREAD_ONCE_INIT;
static uint64_t ring_next_id = 1;

static void ring_buckets_init(void) {
  for (int i = 0; i < RING_BUCKETS; i++) {
    pthread_mutex_init(&ring_buckets[i].mu, NULL);
    cond_init_monotonic(&ring_buckets[i].not_full);
    cond_init_monotonic(&ring_buckets[i].not_empty);
  }
}

static inline AvantRing *ring_ptr(void *buf_obj) {
  return (AvantRing *)(((AvantRingBuf *)buf_obj)->data);
}

static inline RingBucket *ring_bucket(uint64_t id) {
  return &ring_buckets[id & (RING_BUCKETS - 1)];
}

static void ring_deadline(int64_t ms, struct timespec *ts) {
  if (ms > 3153600000000LL) {
    ms = 3153600000000LL;
  }
  clock_gettime(CLOCK_MONOTONIC, ts);
  ts->tv_sec += (time_t)(ms / 1000);
  ts->tv_nsec += (long)((ms % 1000) * 1000000L);
  if (ts->tv_nsec >= 1000000000L) {
    ts->tv_sec += 1;
    ts->tv_nsec -= 1000000000L;
  }
}

static inline void ring_pause(void) {
#if defined(__x86_64__) || defined(__i386__)
  __asm__ volatile("pause" ::: "memory");
#endif
}

void avant_ring_init(void *buf_obj, int64_t cap) {
  if (cap <= 0 || cap > 134217700LL) {
    die_task("invalid buffered channel capacity");
  }
  pthread_once(&ring_buckets_once, ring_buckets_init);
  AvantRingBuf *b = (AvantRingBuf *)buf_obj;
  size_t bytes = sizeof(AvantRing) + (size_t)cap * sizeof(uint64_t);
  if ((size_t)b->cap < bytes) {
    die_task("channel ring buffer too small");
  }
  b->size = (int32_t)bytes;
  AvantRing *r = (AvantRing *)b->data;
  r->id = __atomic_fetch_add(&ring_next_id, 1, __ATOMIC_RELAXED);
  r->cap = cap;
  r->send_waiters = 0;
  r->recv_waiters = 0;
  r->tail = 0;
  r->head = 0;
  for (int64_t i = 0; i < cap; i++) {
    r->seq[i] = (uint64_t)i * 2u;
  }
}

static __attribute__((noinline)) int64_t ring_send_slow(void *buf_obj, int64_t timeout_ms) {
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &buf_obj);
  int has_deadline = 0;
  struct timespec deadline;
  int spins = 0;
  for (;;) {
    AvantRing *r = ring_ptr(buf_obj);
    uint64_t cap = (uint64_t)r->cap;
    uint64_t t = __atomic_load_n(&r->tail, __ATOMIC_RELAXED);
    if (t & RING_CLOSED_BIT) {
      return -1;
    }
    uint64_t idx = t % cap;
    uint64_t s = __atomic_load_n(&r->seq[idx], __ATOMIC_ACQUIRE);
    int64_t diff = (int64_t)s - (int64_t)(t * 2u);
    if (diff == 0) {
      if (__atomic_compare_exchange_n(&r->tail, &t, t + 1, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
        return (int64_t)t;
      }
      continue;
    }
    if (diff < 0) {
      if (timeout_ms == 0) {
        return -1;
      }
      if (spins < RING_SPIN_ITERS && gate_may_spin()) {
        spins++;
        ring_pause();
        continue;
      }
      if (timeout_ms > 0 && !has_deadline) {
        ring_deadline(timeout_ms, &deadline);
        has_deadline = 1;
      }
      RingBucket *bk = ring_bucket(r->id);
      pthread_mutex_lock(&bk->mu);
      __atomic_fetch_add(&r->send_waiters, 1, __ATOMIC_SEQ_CST);
      uint64_t t2 = __atomic_load_n(&r->tail, __ATOMIC_SEQ_CST);
      if (t2 & RING_CLOSED_BIT) {
        __atomic_fetch_sub(&r->send_waiters, 1, __ATOMIC_RELAXED);
        pthread_mutex_unlock(&bk->mu);
        return -1;
      }
      uint64_t s2 = __atomic_load_n(&r->seq[t2 % cap], __ATOMIC_ACQUIRE);
      if ((int64_t)s2 - (int64_t)(t2 * 2u) >= 0) {
        __atomic_fetch_sub(&r->send_waiters, 1, __ATOMIC_RELAXED);
        pthread_mutex_unlock(&bk->mu);
        spins = 0;
        continue;
      }
      int timed_out = 0;
      if (timeout_ms < 0) {
        pool_block();
        pool_cond_wait(&bk->not_full, &bk->mu);
      } else {
        pool_block_as(1);
        int rc = avant_gc_cond_timedwait(&bk->not_full, &bk->mu, &deadline);
        if (rc == ETIMEDOUT) {
          timed_out = 1;
        }
      }
      /* Reload r after native wait: GC may have moved buf_obj/buf_obj->data. */
      r = ring_ptr(buf_obj);
      __atomic_fetch_sub(&r->send_waiters, 1, __ATOMIC_RELAXED);
      pthread_mutex_unlock(&bk->mu);
      pool_resume();
      if (timed_out) {
        return -1;
      }
      spins = 0;
    }
  }
}

/* gc-lint: fast path holds nothing across ring_send_slow (tail return). */
int64_t avant_ring_send_acquire(void *buf_obj, int64_t timeout_ms) {
  AvantRing *r = ring_ptr(buf_obj);
  uint64_t cap = (uint64_t)r->cap;
  uint64_t t = __atomic_load_n(&r->tail, __ATOMIC_RELAXED);
  if (t & RING_CLOSED_BIT) {
    return -1;
  }
  uint64_t s = __atomic_load_n(&r->seq[t % cap], __ATOMIC_ACQUIRE);
  int64_t diff = (int64_t)s - (int64_t)(t * 2u);
  if (diff == 0) {
    if (__atomic_compare_exchange_n(&r->tail, &t, t + 1, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
      return (int64_t)t;
    }
  } else if (diff < 0 && timeout_ms == 0) {
    return -1;
  }
  return ring_send_slow(buf_obj, timeout_ms);
}

void avant_ring_send_commit(void *buf_obj, int64_t pos) {
  AvantRing *r = ring_ptr(buf_obj);
  uint64_t idx = (uint64_t)pos % (uint64_t)r->cap;
  __atomic_store_n(&r->seq[idx], (uint64_t)pos * 2u + 1u, __ATOMIC_RELEASE);
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
  if (__builtin_expect(__atomic_load_n(&r->recv_waiters, __ATOMIC_RELAXED) > 0, 0)) {
    RingBucket *bk = ring_bucket(r->id);
    pthread_mutex_lock(&bk->mu);
    pthread_cond_broadcast(&bk->not_empty);
    pthread_mutex_unlock(&bk->mu);
  }
}

static __attribute__((noinline)) int64_t ring_recv_slow(void *buf_obj, int64_t timeout_ms) {
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &buf_obj);
  int has_deadline = 0;
  struct timespec deadline;
  int spins = 0;
  for (;;) {
    AvantRing *r = ring_ptr(buf_obj);
    uint64_t cap = (uint64_t)r->cap;
    uint64_t h = __atomic_load_n(&r->head, __ATOMIC_RELAXED);
    uint64_t idx = h % cap;
    uint64_t s = __atomic_load_n(&r->seq[idx], __ATOMIC_ACQUIRE);
    int64_t diff = (int64_t)s - (int64_t)(h * 2u + 1u);
    if (diff == 0) {
      if (__atomic_compare_exchange_n(&r->head, &h, h + 1, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
        return (int64_t)h;
      }
      continue;
    }
    if (diff < 0) {
      uint64_t t = __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE);
      uint64_t tpos = t & RING_POS_MASK;
      if (h >= tpos) {
        if ((t & RING_CLOSED_BIT) || timeout_ms == 0) {
          return -1;
        }
      }
      if (spins < RING_SPIN_ITERS && gate_may_spin()) {
        spins++;
        ring_pause();
        continue;
      }
      if (timeout_ms == 0) {
        sched_yield();
        continue;
      }
      if (timeout_ms > 0 && !has_deadline) {
        ring_deadline(timeout_ms, &deadline);
        has_deadline = 1;
      }
      RingBucket *bk = ring_bucket(r->id);
      pthread_mutex_lock(&bk->mu);
      __atomic_fetch_add(&r->recv_waiters, 1, __ATOMIC_SEQ_CST);
      uint64_t h2 = __atomic_load_n(&r->head, __ATOMIC_SEQ_CST);
      uint64_t s2 = __atomic_load_n(&r->seq[h2 % cap], __ATOMIC_ACQUIRE);
      if ((int64_t)s2 - (int64_t)(h2 * 2u + 1u) >= 0) {
        __atomic_fetch_sub(&r->recv_waiters, 1, __ATOMIC_RELAXED);
        pthread_mutex_unlock(&bk->mu);
        spins = 0;
        continue;
      }
      uint64_t t2 = __atomic_load_n(&r->tail, __ATOMIC_SEQ_CST);
      if ((t2 & RING_CLOSED_BIT) && h2 >= (t2 & RING_POS_MASK)) {
        __atomic_fetch_sub(&r->recv_waiters, 1, __ATOMIC_RELAXED);
        pthread_mutex_unlock(&bk->mu);
        return -1;
      }
      int timed_out = 0;
      if (timeout_ms < 0) {
        pool_block();
        pool_cond_wait(&bk->not_empty, &bk->mu);
      } else {
        pool_block_as(1);
        int rc = avant_gc_cond_timedwait(&bk->not_empty, &bk->mu, &deadline);
        if (rc == ETIMEDOUT) {
          timed_out = 1;
        }
      }
      /* Reload r after native wait: GC may have moved buf_obj/buf_obj->data. */
      r = ring_ptr(buf_obj);
      __atomic_fetch_sub(&r->recv_waiters, 1, __ATOMIC_RELAXED);
      pthread_mutex_unlock(&bk->mu);
      pool_resume();
      if (timed_out) {
        return -1;
      }
      spins = 0;
    }
  }
}

/* gc-lint: fast path holds nothing across ring_recv_slow (tail return). */
int64_t avant_ring_recv_acquire(void *buf_obj, int64_t timeout_ms) {
  AvantRing *r = ring_ptr(buf_obj);
  uint64_t cap = (uint64_t)r->cap;
  uint64_t h = __atomic_load_n(&r->head, __ATOMIC_RELAXED);
  uint64_t s = __atomic_load_n(&r->seq[h % cap], __ATOMIC_ACQUIRE);
  int64_t diff = (int64_t)s - (int64_t)(h * 2u + 1u);
  if (diff == 0) {
    if (__atomic_compare_exchange_n(&r->head, &h, h + 1, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
      return (int64_t)h;
    }
  } else if (diff < 0) {
    uint64_t t = __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE);
    if (h >= (t & RING_POS_MASK) && ((t & RING_CLOSED_BIT) || timeout_ms == 0)) {
      return -1;
    }
  }
  return ring_recv_slow(buf_obj, timeout_ms);
}

void avant_ring_recv_commit(void *buf_obj, int64_t pos) {
  AvantRing *r = ring_ptr(buf_obj);
  uint64_t cap = (uint64_t)r->cap;
  uint64_t idx = (uint64_t)pos % cap;
  __atomic_store_n(&r->seq[idx], ((uint64_t)pos + cap) * 2u, __ATOMIC_RELEASE);
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
  if (__builtin_expect(__atomic_load_n(&r->send_waiters, __ATOMIC_RELAXED) > 0, 0)) {
    RingBucket *bk = ring_bucket(r->id);
    pthread_mutex_lock(&bk->mu);
    pthread_cond_broadcast(&bk->not_full);
    pthread_mutex_unlock(&bk->mu);
  }
}

void avant_ring_close(void *buf_obj) {
  AvantRing *r = ring_ptr(buf_obj);
  RingBucket *bk = ring_bucket(r->id);
  pthread_mutex_lock(&bk->mu);
  __atomic_fetch_or(&r->tail, RING_CLOSED_BIT, __ATOMIC_ACQ_REL);
  pthread_cond_broadcast(&bk->not_full);
  pthread_cond_broadcast(&bk->not_empty);
  pthread_mutex_unlock(&bk->mu);
}
