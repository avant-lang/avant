/* HARD-3: Foreign C pthread stress fixture for sync.Callback(T).
 * Mimics nats.c / libmongoc / hiredis event-loop threads concurrently invoking
 * pinned Avant closures via void* userdata while Avant threads churn the GC. */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>

typedef int64_t (*avant_stress_cb_t)(void *userdata, int32_t worker_id, int32_t seq);

typedef struct StressWorker {
  pthread_t tid;
  avant_stress_cb_t cb;
  void *userdata;
  int32_t worker_id;
  int32_t iters;
  int64_t sum;
} StressWorker;

typedef struct StressGroup {
  int32_t n_threads;
  StressWorker *workers;
} StressGroup;

static void *stress_worker_main(void *arg) {
  StressWorker *w = (StressWorker *)arg;
  int64_t acc = 0;
  for (int32_t i = 0; i < w->iters; i++) {
    acc += w->cb(w->userdata, w->worker_id, i);
  }
  w->sum = acc;
  return NULL;
}

void *cb_stress_start(avant_stress_cb_t cb, void *userdata, int32_t n_threads, int32_t iters) {
  if (n_threads <= 0 || iters <= 0) {
    return NULL;
  }
  StressGroup *g = (StressGroup *)calloc(1, sizeof(StressGroup));
  if (!g) {
    return NULL;
  }
  g->n_threads = n_threads;
  g->workers = (StressWorker *)calloc((size_t)n_threads, sizeof(StressWorker));
  if (!g->workers) {
    free(g);
    return NULL;
  }
  for (int32_t i = 0; i < n_threads; i++) {
    g->workers[i].cb = cb;
    g->workers[i].userdata = userdata;
    g->workers[i].worker_id = i;
    g->workers[i].iters = iters;
    if (pthread_create(&g->workers[i].tid, NULL, stress_worker_main, &g->workers[i]) != 0) {
      for (int32_t j = 0; j < i; j++) {
        pthread_join(g->workers[j].tid, NULL);
      }
      free(g->workers);
      free(g);
      return NULL;
    }
  }
  return (void *)g;
}

int64_t cb_stress_join(void *handle) {
  StressGroup *g = (StressGroup *)handle;
  if (!g) {
    return -1;
  }
  int64_t total = 0;
  for (int32_t i = 0; i < g->n_threads; i++) {
    pthread_join(g->workers[i].tid, NULL);
    total += g->workers[i].sum;
  }
  free(g->workers);
  free(g);
  return total;
}
