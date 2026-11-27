/* The chaos points of the runtime's concurrent code: a check-mode build
 * (sh runtime/build.sh --sanitize=chaos, which defines AVANT_CHAOS) makes
 * each point a call that, at random, yields the CPU or sleeps a few
 * hundred microseconds, so the interleavings a quiet machine rarely shows
 * (a wake between a test and a park, a lock taken between two reads of a
 * word, a collection requested while a thread turns native) come up in a
 * few hundred runs. In every other build a point is nothing: no code, no
 * byte of an object changes.
 *
 * A point's number names its kind (avant_task.c lists them), so a failure
 * can be narrowed to some kinds (AVANT_CHAOS_POINTS, a mask of the numbers
 * 0 to 63). avant_chaos_point (avant_task.c) neither allocates nor takes a
 * lock; it calls only sched_yield and nanosleep. tools/chaos.sh runs the
 * threads fixtures under this build. */
#ifndef AVANT_CHAOS_H
#define AVANT_CHAOS_H

#ifdef AVANT_CHAOS
void avant_chaos_point(int where);
#define AVANT_CHAOS_POINT(w) avant_chaos_point(w)
#else
#define AVANT_CHAOS_POINT(w) ((void)0)
#endif

#endif
