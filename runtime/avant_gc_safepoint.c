#define _GNU_SOURCE
#define _DEFAULT_SOURCE

#include "avant_gc_internal.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* Threads stop at safepoints, so no thread's C
 * code runs while a collection moves what it holds. Every registered
 * thread is in one of three
 * states (ThreadReg.state):
 *
 *   running      it may read and write the heap; it stops only at a
 *                safepoint: a collecting call (avant_alloc's slow path,
 *                the entry of gc_collect), avant_gc_poll (generated
 *                code's loop back-edges in shared programs), or the end
 *                of a native region;
 *   at safepoint it waits in gc_safepoint_slow while a collection is
 *                requested; its references are all in root slots (frame
 *                slots, runtime C's handle scopes, runtime-held slots);
 *   native       it runs C that touches no heap object it has not pinned
 *                (a blocking wait, the HTTP loop's poll); returning to
 *                running waits while a collection is in progress.
 *
 * The handshake. A thread that collects (gc_collect) releases the world
 * lock, raises avant_gc_requested under hs_mu (when another thread holds
 * the request it stops at a safepoint instead and returns 0), waits until
 * every other registered thread is at a safepoint or native, takes the
 * world lock again and collects; then gc_resume_world clears the request
 * and wakes the stopped threads. Single-threaded programs run the same
 * protocol with nobody to wait for (one lock and one store per
 * collection), so a thread that registers during a collection waits for
 * its end.
 *
 * The five no-deadlock rules, as kept here:
 *   1. The collector holds no runtime lock while it waits: gc_collect
 *      releases the world lock before gc_stop_world, and hs_mu is
 *      released by the condition wait (barriers take no lock:
 *      per-thread remembered buffers).
 *   2. A thread blocked in a runtime wait is native (gc_lock,
 *      gc_cond_wait, avant_gc_native_begin/end around the pool's, the
 *      join's, .parallel's, the gates' and the I/O waits). A brief lock
 *      whose holder never reaches a safepoint while it holds it (the
 *      world lock in never-collecting entries, the registry
 *      locks of avant_http.c and avant_re.c) stays a plain lock: a thread
 *      blocked on it waits only for a running thread that will release it
 *      without stopping, and making it native would let a collection move
 *      what the caller of a never-collecting entry holds in registers.
 *   3. The HTTP loops run us_loop_run native and return to running for
 *      each dispatch into Avant (avant_http.c).
 *   4. A foreign thread (registered by its first avant_gc_enter) is
 *      native between callbacks: its outermost avant_gc_leave begins a
 *      native region and its next avant_gc_enter ends it.
 *   5. Leaf functions do not poll (V15): the wait for a numeric leaf
 *      loop is measured (pause_hs_max_ns) and accepted.
 *
 * The flag and the states use sequentially consistent atomics, so a
 * thread that turns running sees a request raised before the collector
 * looked at its state, or the collector sees it running and waits
 * (Dekker); every change the collector waits for is announced under
 * hs_mu. */

atomic_int avant_gc_requested;

/* The requester's wait for the other threads to stop reads their states
 * again at least this often (hs_raise_locked). */
#define HS_TICK_MS 20

static uint64_t hs_now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void hs_announce(void) {
  pthread_mutex_lock(&gc_heap.hs_mu);
  pthread_cond_broadcast(&gc_heap.hs_stopped_cv);
  pthread_mutex_unlock(&gc_heap.hs_mu);
}

/* Waits under hs_mu, as STATE, until no collection is requested; the
 * caller holds hs_mu and leaves the state to set afterwards. */
static void hs_wait_locked(int state) {
  atomic_store(&gc_thread.reg.state, state);
  pthread_cond_broadcast(&gc_heap.hs_stopped_cv);
  while (atomic_load(&avant_gc_requested)) {
    pthread_cond_wait(&gc_heap.hs_resume_cv, &gc_heap.hs_mu);
  }
}

void gc_safepoint_slow(void) {
  if (!gc_thread.reg.head || gc_thread.nogc || gc_thread.collector || gc_thread.native_on) {
    return;
  }
  GC_CHAOS(19);
  pthread_mutex_lock(&gc_heap.hs_mu);
  if (atomic_load(&avant_gc_requested)) {
    hs_wait_locked(GC_SAFEPOINT);
    GC_CHAOS(20);
  }
  atomic_store(&gc_thread.reg.state, GC_RUNNING);
  pthread_mutex_unlock(&gc_heap.hs_mu);
}

void avant_gc_poll(void) {
  gc_safepoint_slow();
}

static int others_running(void);
static uint64_t hs_stall_reports;

/* AVANT_GC_VERIFY=1: the handshake has waited
 * gc_heap.set.stall_ms for the threads still running. Each is reported
 * with its kernel thread id, its name, and the innermost frame record a
 * generated function linked on its chain, with what lies above it (user
 * C's frames from avant_gc_enter, runtime C's scopes); the collection
 * keeps waiting. A generated function with no root slot links no record,
 * so the function named may be a caller of the one that called the C
 * (the report says so). A running thread that does not
 * arrive runs C that blocks or loops without avant_gc_native_begin/end
 * around it (or a long loop that has no safepoint, a leaf, rule 5). The
 * chain is read while that thread runs: it is stuck below its innermost
 * frame, and the walk is bounded. Under hs_mu. */
/* Not inlined and not instrumented: it reads a running thread's frames on
 * purpose (above), which ThreadSanitizer reports as races once the
 * generated code is instrumented; inlined into hs_raise_locked, a
 * suppression naming it would hide the handshake's real races. */
__attribute__((noinline, no_sanitize("thread"))) static void hs_report_stalled(uint64_t waited_ns) {
  ThreadReg *t;
  for (t = gc_heap.threads; t; t = t->next) {
    const Frame *gen = NULL;
    uint32_t above_c = 0;
    uint32_t above_scope = 0;
    uint32_t depth = 0;
    char name[32] = "?";
    char path[64];
    FILE *fp;
    if (t == &gc_thread.reg || atomic_load(&t->state) != GC_RUNNING) {
      continue;
    }
    if (hs_stall_reports++ >= 32) {
      continue;
    }
    snprintf(path, sizeof path, "/proc/self/task/%d/comm", t->tid);
    if ((fp = fopen(path, "re"))) {
      if (fgets(name, sizeof name, fp)) {
        name[strcspn(name, "\n")] = 0;
      }
      fclose(fp);
    }
    EACH_FRAME(gc_thread_frames(t), f, {
      if (depth++ >= 100000) {
        break;
      }
      if (gc_frame_generated(f)) {
        gen = f;
        break;
      }
      if (gc_frame_scope(f) & AVANT_GC_SCOPE_OPEN) {
        above_scope++;
      } else {
        above_c++;
      }
    });
    if (gen) {
      fprintf(stderr,
              "avant gc verify: a collection has waited %.1f s for thread %d (%s) to reach a safepoint; it is running, "
              "and the innermost generated function with a frame record on its chain has it at %p (%u root slots; %u C "
              "frame(s) and %u runtime scope(s) above it, stack %p-%p): C called from that function, or from a function "
              "it calls that keeps no frame record (one with no root slot), blocks or loops without "
              "avant_gc_native_begin/end around it (the collection keeps waiting)\n",
              (double)waited_ns / 1e9, t->tid, name, (const void *)gen, gc_frame_slot_count(gen), above_c, above_scope,
              t->stack_lo,
              t->stack_hi);
    } else {
      fprintf(stderr,
              "avant gc verify: a collection has waited %.1f s for thread %d (%s) to reach a safepoint; it is running, "
              "with no generated frame on its chain (%u C frame(s), %u runtime scope(s), stack %p-%p): C that blocks "
              "or loops needs avant_gc_native_begin/end around it (the collection keeps waiting)\n",
              (double)waited_ns / 1e9, t->tid, name, above_c, above_scope, t->stack_lo, t->stack_hi);
    }
  }
}

/* The handshake's wait under the verifier: the condition wait with a
 * deadline, a report at every stall_ms waited. The deadline is on
 * CLOCK_MONOTONIC, hs_stopped_cv's clock (gc_heap_static_init): it used
 * to be read from CLOCK_REALTIME,
 * so a step of the wall clock during a stall moved the next report (a
 * step forward of an hour held it back by an hour). Under hs_mu. */
static void hs_wait_verify(uint64_t t0) {
  uint64_t step = gc_heap.set.stall_ms * 1000000ull;
  uint64_t next = t0 + step;
  while (others_running()) {
    struct timespec ts;
    uint64_t now = hs_now_ns();
    if (now >= next) {
      hs_report_stalled(now - t0);
      next = now + step;
    }
    ts.tv_sec = (time_t)(next / 1000000000ull);
    ts.tv_nsec = (long)(next % 1000000000ull);
    GC_CHAOS(30);
    pthread_cond_timedwait(&gc_heap.hs_stopped_cv, &gc_heap.hs_mu, &ts);
  }
}

static int others_running(void) {
  ThreadReg *t;
  for (t = gc_heap.threads; t; t = t->next) {
    if (t != &gc_thread.reg && atomic_load(&t->state) == GC_RUNNING) {
      return 1;
    }
  }
  return 0;
}

/* The request is raised by this thread, which then waits until every
 * other registered thread is at a safepoint or native. Under hs_mu, with
 * no request raised. */
static void hs_raise_locked(void) {
  uint64_t t0;
  int others;
  atomic_store(&avant_gc_requested, 1);
  GC_CHAOS(16);
  gc_thread.collector = 1;
  others = gc_heap.threads && (gc_heap.threads != &gc_thread.reg || gc_heap.threads->next);
  if (others) {
    t0 = hs_now_ns();
    if (gc_heap.set.verify && gc_heap.set.stall_ms) {
      hs_wait_verify(t0);
    } else {
      while (others_running()) {
        /* A tick of HS_TICK_MS: a thread that turned native from a
         * fault handler announces it only when the handshake's mutex is
         * free (avant_gc_native_begin_signal), so its state is read
         * again without a wake. */
        struct timespec ts;
        uint64_t next = hs_now_ns() + HS_TICK_MS * 1000000ull;
        ts.tv_sec = (time_t)(next / 1000000000ull);
        ts.tv_nsec = (long)(next % 1000000000ull);
        GC_CHAOS(17);
        pthread_cond_timedwait(&gc_heap.hs_stopped_cv, &gc_heap.hs_mu, &ts);
      }
    }
    {
      uint64_t dt = hs_now_ns() - t0;
      gc_heap.ctr.pause.hs_n++;
      gc_heap.ctr.pause.hs_ns += dt;
      if (dt > gc_heap.ctr.pause.hs_max_ns) {
        gc_heap.ctr.pause.hs_max_ns = dt;
      }
    }
  }
}

int gc_stop_world(void) {
  pthread_mutex_lock(&gc_heap.hs_mu);
  if (atomic_load(&avant_gc_requested)) {
    /* Another thread is collecting: stop here until it is done. A thread
     * that is not registered (no frame yet) cannot be told apart from
     * the others; it waits too. */
    hs_wait_locked(GC_SAFEPOINT);
    GC_CHAOS(31);
    atomic_store(&gc_thread.reg.state, GC_RUNNING);
    pthread_mutex_unlock(&gc_heap.hs_mu);
    return 0;
  }
  hs_raise_locked();
  pthread_mutex_unlock(&gc_heap.hs_mu);
  return 1;
}

/* A collection's handshake without the world lock's round trip: a
 * stress collection's, and every collection of a program with one thread
 * (gc_collect). The caller holds the world lock. When no other thread
 * is running (each is native or stopped at a safepoint), there is
 * nothing to wait for, so rule 1 (no runtime lock
 * held while the collector waits) does not ask for the world lock to be
 * released: the request is raised under hs_mu and the collection runs at
 * once. Releasing it anyway, as gc_stop_world's caller must, handed it to
 * a thread blocked on it in gc_lock (native while it waits): that thread
 * turned running, met the request, gave the lock back and waited on
 * hs_resume_cv until this collection's end, a condition-variable round
 * trip and two lock hand-offs per collection (runtime_roots.av under the
 * stress mode: 96% of its 966,833 collections found no thread running).
 * Returns 1 with the request held (gc_resume_world ends it), as
 * gc_stop_world does; 0 when another thread holds the request or one is
 * running, with nothing changed (the request raised for the check is
 * dropped and its waiters woken), and the caller takes the full
 * handshake. The request is raised before the states are read, as in
 * gc_stop_world (Dekker: a thread that turns running after the read sees
 * it and waits at its safepoint; it holds no world lock, since this
 * thread does). */
int gc_stop_world_held(void) {
  int others;
  pthread_mutex_lock(&gc_heap.hs_mu);
  if (atomic_load(&avant_gc_requested)) {
    pthread_mutex_unlock(&gc_heap.hs_mu);
    return 0;
  }
  atomic_store(&avant_gc_requested, 1);
  GC_CHAOS(18);
  if (others_running()) {
    atomic_store(&avant_gc_requested, 0);
    pthread_cond_broadcast(&gc_heap.hs_resume_cv);
    pthread_mutex_unlock(&gc_heap.hs_mu);
    return 0;
  }
  gc_thread.collector = 1;
  others = gc_heap.threads && (gc_heap.threads != &gc_thread.reg || gc_heap.threads->next);
  if (others) {
    /* A handshake that waited for nothing, counted as gc_stop_world
     * counts one (AVANT_GC_STATS' handshakes), and as held. */
    gc_heap.ctr.pause.hs_n++;
    gc_heap.ctr.pause.hs_held++;
  }
  pthread_mutex_unlock(&gc_heap.hs_mu);
  return 1;
}

void gc_resume_world(void) {
  pthread_mutex_lock(&gc_heap.hs_mu);
  gc_thread.collector = 0;
  atomic_store(&avant_gc_requested, 0);
  pthread_cond_broadcast(&gc_heap.hs_resume_cv);
  pthread_mutex_unlock(&gc_heap.hs_mu);
}

/* Registration (avant_gc_roots.c calls these with the thread's ThreadReg
 * filled): a new thread joins the list as running, but never while a
 * collection is requested (it waits for the end, under hs_mu, so the
 * collector's view of the list does not change under it). */
void gc_thread_registered(int foreign) {
  int became_shared = 0;
  gc_thread.reg.owner = &gc_thread;
  gc_thread.foreign = foreign;
  atomic_store(&gc_thread.reg.state, GC_RUNNING);
  GC_CHAOS(26);
  pthread_mutex_lock(&gc_heap.hs_mu);
  while (atomic_load(&avant_gc_requested)) {
    pthread_cond_wait(&gc_heap.hs_resume_cv, &gc_heap.hs_mu);
  }
  pthread_mutex_lock(&gc_heap.threads_mu);
  gc_thread.reg.next = gc_heap.threads;
  gc_heap.threads = &gc_thread.reg;
  if (gc_thread.reg.next && atomic_load_explicit(&g_avant_shared, memory_order_acquire) == 0) {
    atomic_store_explicit(&g_avant_shared, 1, memory_order_release);
    became_shared = 1;
  }
  pthread_mutex_unlock(&gc_heap.threads_mu);
  GC_CHAOS(27);
  /* The thread that makes the program shared waits, by a handshake, until
   * the one mutator before it has reached a safepoint: until then that
   * mutator may be inside an allocation without the world lock (the
   * inline path, avant_alloc's unlocked fast path, avant_alloc_slow's
   * search for room), which read the shared flag before it was set;
   * after its safepoint it takes the locked path. Without this a new
   * thread's first allocation could race with it (found by the
   * handshake's proof of rule 4: "object too large" under
   * AVANT_GC_VERIFY=1, a corrupted header). While it is stopped its
   * single-mutator inline state (state 1, whose allocations are counted
   * from its cursor, without a lock) is cleared and its late start bits
   * built: from now on a thread bumps only in a hole the slow path
   * charged to it.
   *
   * The request is raised under hs_mu in the same hold that set the
   * flag, so nothing comes between them. When it was raised after hs_mu
   * was released, a third thread could register in between (it saw the
   * flag set, so it did not wait) and allocate under the world lock
   * while the one mutator was still in its unlocked allocation, both
   * taking blocks from the same lists; and when that third thread's
   * collection held the request first, this one stopped for it and
   * skipped the clearing and the start bits altogether (a thread
   * registering under the stress mode: about 1 run in 100 of four C
   * threads calling back at once). */
  if (became_shared) {
    hs_raise_locked();
  }
  pthread_mutex_unlock(&gc_heap.hs_mu);
  if (became_shared) {
    gc_alloc_shared_now();
    gc_resume_world();
  }
}

/* Unregistration: the thread leaves the list under hs_mu (a collector
 * waiting for it is woken: it no longer counts). It holds no heap
 * reference once it unregisters. */
void gc_thread_unregistering(void) {
  GC_CHAOS(28);
  pthread_mutex_lock(&gc_heap.hs_mu);
  while (atomic_load(&gc_thread.reg.state) != GC_RUNNING && atomic_load(&avant_gc_requested)) {
    pthread_cond_wait(&gc_heap.hs_resume_cv, &gc_heap.hs_mu);
  }
  pthread_mutex_lock(&gc_heap.threads_mu);
  gc_root_ctr_leave();
  {
    ThreadReg **pp = &gc_heap.threads;
    while (*pp) {
      if (*pp == &gc_thread.reg) {
        *pp = gc_thread.reg.next;
        break;
      }
      pp = &(*pp)->next;
    }
  }
  gc_thread.reg.head = NULL;
  gc_thread.reg.next = NULL;
  pthread_mutex_unlock(&gc_heap.threads_mu);
  GC_CHAOS(29);
  pthread_cond_broadcast(&gc_heap.hs_stopped_cv);
  pthread_mutex_unlock(&gc_heap.hs_mu);
}

/* A registered thread that is exiting (the thread-exit hook,
 * avant_gc_roots.c) leaves whatever state it exited in for
 * running, so it can unregister as avant_gc_unregister_thread does: a
 * no-GC region and native regions are closed (a foreign thread is native
 * between callbacks, rule 4). Ending the native region waits while a
 * collection is in progress, as every return to running does; that
 * collection did not wait for this thread (it is native), so the wait
 * ends when the collection does. A thread that exits running (it never
 * returned to native) is waited for by a collection being requested, and
 * the unregistration that follows removes it under hs_mu and wakes that
 * collector: in neither case does the handshake wait for an exited
 * thread. */
void gc_thread_exiting(void) {
  gc_thread.nogc = 0;
  gc_thread.hold = 0;
  avant_gc_hold_open = 0;
  gc_thread.hold_young = 0;
  gc_thread.base_native = 0;
  if (gc_thread.native > 0) {
    gc_thread.native = 1;
    avant_gc_native_end();
  }
}

/* Native regions (rule 2). They nest; the outermost begin and end change
 * the state. Inside the thread's own no-GC region, or on an unregistered
 * thread, the state does not change (a region holds references in C that
 * no collection may move, so its thread must not let one run). */
void avant_gc_native_begin(void) {
  if (gc_thread.native++ > 0) {
    return;
  }
  if (!gc_thread.reg.head || gc_thread.nogc || gc_thread.collector) {
    gc_thread.native_on = 0;
    return;
  }
  gc_thread.native_on = 1;
  GC_CHAOS(21);
  atomic_store(&gc_thread.reg.state, GC_NATIVE);
  GC_CHAOS(22);
  if (atomic_load(&avant_gc_requested)) {
    hs_announce();
  }
}

/* avant_gc_native_begin for a thread that will never run again, called
 * from a fault handler (the exit claim's loser, avant_rt_traps.c): the
 * state is stored native, and a waiting collection is woken only when
 * the handshake's mutex is free; when it is not (another thread holds
 * it, or this one did when it faulted) the requester's ticks read the
 * state (hs_raise_locked). Never waits for a lock. */
__attribute__((visibility("hidden"))) void avant_gc_native_begin_signal(void) {
  if (gc_thread.native++ > 0) {
    return;
  }
  if (!gc_thread.reg.head || gc_thread.nogc || gc_thread.collector) {
    gc_thread.native_on = 0;
    return;
  }
  gc_thread.native_on = 1;
  atomic_store(&gc_thread.reg.state, GC_NATIVE);
}

/* The end of the outermost native region; M, when not NULL, is a mutex
 * the thread holds, released while it waits for a collection to end
 * (the collector may need it: the world lock) and held again before
 * returning. */
static void native_end_holding(pthread_mutex_t *m) {
  if (gc_thread.native <= 0) {
    gc_die("native end without begin");
  }
  if (--gc_thread.native > 0) {
    return;
  }
  if (!gc_thread.native_on) {
    return;
  }
  gc_thread.native_on = 0;
  for (;;) {
    GC_CHAOS(23);
    atomic_store(&gc_thread.reg.state, GC_RUNNING);
    GC_CHAOS(24);
    if (!atomic_load(&avant_gc_requested)) {
      return;
    }
    /* A collection is requested or running: back to native, and wait. */
    if (m) {
      pthread_mutex_unlock(m);
    }
    pthread_mutex_lock(&gc_heap.hs_mu);
    hs_wait_locked(GC_NATIVE);
    pthread_mutex_unlock(&gc_heap.hs_mu);
    GC_CHAOS(25);
    if (m) {
      pthread_mutex_lock(m);
    }
  }
}

void avant_gc_native_end(void) {
  native_end_holding(NULL);
}

void gc_lock(pthread_mutex_t *m) {
  if (pthread_mutex_trylock(m) == 0) {
    return;
  }
  avant_gc_native_begin();
  pthread_mutex_lock(m);
  native_end_holding(m);
}

static void hs_realtime_deadline(struct timespec *ts, int ms) {
  clock_gettime(CLOCK_REALTIME, ts);
  ts->tv_sec += ms / 1000;
  ts->tv_nsec += (long)(ms % 1000) * 1000000L;
  if (ts->tv_nsec >= 1000000000L) {
    ts->tv_sec++;
    ts->tv_nsec -= 1000000000L;
  }
}

/* Bounded hs_wait_locked: 1 when no collection is requested before TS,
 * 0 on timeout (caller still holds hs_mu). hs_resume_cv uses CLOCK_REALTIME. */
static int hs_wait_locked_bounded(int state, const struct timespec *ts) {
  atomic_store(&gc_thread.reg.state, state);
  pthread_cond_broadcast(&gc_heap.hs_stopped_cv);
  while (atomic_load(&avant_gc_requested)) {
    if (pthread_cond_timedwait(&gc_heap.hs_resume_cv, &gc_heap.hs_mu, ts) == ETIMEDOUT) {
      return !atomic_load(&avant_gc_requested);
    }
  }
  return 1;
}

static void native_begin_bounded(const struct timespec *ts) {
  if (gc_thread.native++ > 0) {
    return;
  }
  if (!gc_thread.reg.head || gc_thread.nogc || gc_thread.collector) {
    gc_thread.native_on = 0;
    return;
  }
  gc_thread.native_on = 1;
  GC_CHAOS(21);
  atomic_store(&gc_thread.reg.state, GC_NATIVE);
  GC_CHAOS(22);
  if (atomic_load(&avant_gc_requested)) {
    if (pthread_mutex_timedlock(&gc_heap.hs_mu, ts) == 0) {
      pthread_cond_broadcast(&gc_heap.hs_stopped_cv);
      pthread_mutex_unlock(&gc_heap.hs_mu);
    }
  }
}

/* Bounded native_end_holding: returns 1 when M (if non-NULL) is held and
 * no collection is requested, 0 when the deadline TS expires (M is not
 * held). */
static int native_end_holding_bounded(pthread_mutex_t *m, const struct timespec *ts) {
  if (gc_thread.native <= 0) {
    gc_die("native end without begin");
  }
  if (--gc_thread.native > 0) {
    return 1;
  }
  if (!gc_thread.native_on) {
    return 1;
  }
  gc_thread.native_on = 0;
  for (;;) {
    GC_CHAOS(23);
    atomic_store(&gc_thread.reg.state, GC_RUNNING);
    GC_CHAOS(24);
    if (!atomic_load(&avant_gc_requested)) {
      return 1;
    }
    if (m) {
      pthread_mutex_unlock(m);
    }
    if (pthread_mutex_timedlock(&gc_heap.hs_mu, ts) != 0) {
      return 0;
    }
    if (!hs_wait_locked_bounded(GC_NATIVE, ts)) {
      pthread_mutex_unlock(&gc_heap.hs_mu);
      return 0;
    }
    pthread_mutex_unlock(&gc_heap.hs_mu);
    GC_CHAOS(25);
    if (m) {
      if (pthread_mutex_timedlock(m, ts) != 0) {
        return 0;
      }
    }
  }
}

/* gc_lock waiting at most MS milliseconds: 1 with M held, 0 without it
 * (the exit-time check's locks, which a thread that faulted holding one
 * never gives back). */
int gc_lock_bounded(pthread_mutex_t *m, int ms) {
  struct timespec ts;
  int rc;
  if (pthread_mutex_trylock(m) == 0) {
    return 1;
  }
  hs_realtime_deadline(&ts, ms);
  native_begin_bounded(&ts);
  rc = pthread_mutex_timedlock(m, &ts);
  if (!native_end_holding_bounded(rc == 0 ? m : NULL, &ts)) {
    return 0;
  }
  return rc == 0;
}

/* gc_stop_world for the exit-time check: -1 when the handshake's mutex
 * or an in-progress collection does not finish within MS milliseconds
 * (nothing raised), else as gc_stop_world. */
int gc_stop_world_bounded(int ms) {
  struct timespec ts;
  hs_realtime_deadline(&ts, ms);
  if (!gc_lock_bounded(&gc_heap.hs_mu, ms)) {
    return -1;
  }
  if (atomic_load(&avant_gc_requested)) {
    int ok = hs_wait_locked_bounded(GC_SAFEPOINT, &ts);
    atomic_store(&gc_thread.reg.state, GC_RUNNING);
    pthread_mutex_unlock(&gc_heap.hs_mu);
    return ok ? 0 : -1;
  }
  hs_raise_locked();
  pthread_mutex_unlock(&gc_heap.hs_mu);
  return 1;
}

void gc_cond_wait(pthread_cond_t *cv, pthread_mutex_t *m) {
  avant_gc_native_begin();
  pthread_cond_wait(cv, m);
  native_end_holding(m);
}

__attribute__((visibility("hidden"))) void avant_gc_lock(pthread_mutex_t *m) {
  gc_lock(m);
}

__attribute__((visibility("hidden"))) void avant_gc_cond_wait(pthread_cond_t *cv, pthread_mutex_t *m) {
  gc_cond_wait(cv, m);
}

__attribute__((visibility("hidden"))) int avant_gc_cond_timedwait(pthread_cond_t *cv, pthread_mutex_t *m,
                                                                 const struct timespec *deadline) {
  int rc;
  avant_gc_native_begin();
  rc = pthread_cond_timedwait(cv, m, deadline);
  native_end_holding(m);
  return rc;
}
