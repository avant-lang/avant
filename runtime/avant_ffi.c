#define _POSIX_C_SOURCE 200809L
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ==================== Thread-Safe Opaque FFI Handle Table ==================== */
/* Linked on demand (compiler/pipeline.av) only when a program imports std.ffi,
 * keeping non-FFI binaries free of pthread_rwlock_* PLT entries and code. */

typedef struct {
  pthread_mutex_t mu;
  pthread_cond_t cv;
  void *ptr;
  int64_t active;
  int closed;
  int finishing;
} AvantFfiHandle;

typedef struct {
  int64_t id;
  AvantFfiHandle *h;
} AvantFfiHandleSlot;

static pthread_rwlock_t g_ffi_handles_rw = PTHREAD_RWLOCK_INITIALIZER;
static AvantFfiHandleSlot *g_ffi_handles = NULL;
static size_t g_ffi_handles_cap = 0;
static int64_t g_ffi_handles_next_id = 1;

#define FFI_BORROW_STACK_CAP 32
static _Thread_local int64_t g_ffi_borrows[FFI_BORROW_STACK_CAP];
static _Thread_local int g_ffi_borrow_n = 0;

static int ffi_handle_borrowed_by_self(int64_t id) {
  for (int i = 0; i < g_ffi_borrow_n; i++) {
    if (g_ffi_borrows[i] == id) {
      return 1;
    }
  }
  return 0;
}

static AvantFfiHandle *ffi_handle_find_locked(int64_t id) {
  if (id <= 0) {
    return NULL;
  }
  for (size_t i = 0; i < g_ffi_handles_cap; i++) {
    if (g_ffi_handles[i].id == id) {
      return g_ffi_handles[i].h;
    }
  }
  return NULL;
}

int64_t avant_ffi_handle_new(void *ptr) {
  if (!ptr) {
    return 0;
  }
  AvantFfiHandle *h = (AvantFfiHandle *)calloc(1, sizeof(AvantFfiHandle));
  if (!h) {
    return 0;
  }
  if (pthread_mutex_init(&h->mu, NULL) != 0) {
    free(h);
    return 0;
  }
  if (pthread_cond_init(&h->cv, NULL) != 0) {
    pthread_mutex_destroy(&h->mu);
    free(h);
    return 0;
  }
  h->ptr = ptr;

  pthread_rwlock_wrlock(&g_ffi_handles_rw);
  size_t slot = g_ffi_handles_cap;
  for (size_t i = 0; i < g_ffi_handles_cap; i++) {
    if (g_ffi_handles[i].id == 0) {
      slot = i;
      break;
    }
  }
  if (slot == g_ffi_handles_cap) {
    if (g_ffi_handles_cap > SIZE_MAX / 2 / sizeof(AvantFfiHandleSlot)) {
      pthread_rwlock_unlock(&g_ffi_handles_rw);
      pthread_cond_destroy(&h->cv);
      pthread_mutex_destroy(&h->mu);
      free(h);
      return 0;
    }
    size_t new_cap = g_ffi_handles_cap ? g_ffi_handles_cap * 2 : 16;
    AvantFfiHandleSlot *grown = (AvantFfiHandleSlot *)realloc(g_ffi_handles, new_cap * sizeof(AvantFfiHandleSlot));
    if (!grown) {
      pthread_rwlock_unlock(&g_ffi_handles_rw);
      pthread_cond_destroy(&h->cv);
      pthread_mutex_destroy(&h->mu);
      free(h);
      return 0;
    }
    memset(grown + g_ffi_handles_cap, 0, (new_cap - g_ffi_handles_cap) * sizeof(AvantFfiHandleSlot));
    g_ffi_handles = grown;
    slot = g_ffi_handles_cap;
    g_ffi_handles_cap = new_cap;
  }
  int64_t id = 0;
  for (;;) {
    id = g_ffi_handles_next_id;
    g_ffi_handles_next_id = (g_ffi_handles_next_id == INT64_MAX) ? 1 : (g_ffi_handles_next_id + 1);
    if (!ffi_handle_find_locked(id)) {
      break;
    }
  }
  g_ffi_handles[slot].id = id;
  g_ffi_handles[slot].h = h;
  pthread_rwlock_unlock(&g_ffi_handles_rw);
  return id;
}

void *avant_ffi_handle_acquire(int64_t id) {
  void *ptr = NULL;
  pthread_rwlock_rdlock(&g_ffi_handles_rw);
  AvantFfiHandle *h = ffi_handle_find_locked(id);
  if (h) {
    pthread_mutex_lock(&h->mu);
    if (!h->closed) {
      h->active += 1;
      ptr = h->ptr;
    }
    pthread_mutex_unlock(&h->mu);
  }
  pthread_rwlock_unlock(&g_ffi_handles_rw);
  if (ptr && g_ffi_borrow_n < FFI_BORROW_STACK_CAP) {
    g_ffi_borrows[g_ffi_borrow_n++] = id;
  }
  return ptr;
}

void avant_ffi_handle_release(int64_t id) {
  for (int i = g_ffi_borrow_n; i > 0; i--) {
    if (g_ffi_borrows[i - 1] == id) {
      g_ffi_borrows[i - 1] = g_ffi_borrows[--g_ffi_borrow_n];
      break;
    }
  }
  pthread_rwlock_rdlock(&g_ffi_handles_rw);
  AvantFfiHandle *h = ffi_handle_find_locked(id);
  if (h) {
    pthread_mutex_lock(&h->mu);
    if (h->active > 0) {
      h->active -= 1;
    }
    if (h->active == 0 && h->closed) {
      pthread_cond_broadcast(&h->cv);
    }
    pthread_mutex_unlock(&h->mu);
  }
  pthread_rwlock_unlock(&g_ffi_handles_rw);
}

int32_t avant_ffi_handle_is_closed(int64_t id) {
  int32_t closed = 1;
  pthread_rwlock_rdlock(&g_ffi_handles_rw);
  AvantFfiHandle *h = ffi_handle_find_locked(id);
  if (h) {
    pthread_mutex_lock(&h->mu);
    closed = h->closed ? 1 : 0;
    pthread_mutex_unlock(&h->mu);
  }
  pthread_rwlock_unlock(&g_ffi_handles_rw);
  return closed;
}

void *avant_ffi_handle_begin_close(int64_t id) {
  void *ptr = NULL;
  pthread_rwlock_rdlock(&g_ffi_handles_rw);
  AvantFfiHandle *h = ffi_handle_find_locked(id);
  if (h) {
    pthread_mutex_lock(&h->mu);
    if (!h->closed) {
      h->closed = 1;
      ptr = h->ptr;
    }
    pthread_mutex_unlock(&h->mu);
  }
  pthread_rwlock_unlock(&g_ffi_handles_rw);
  return ptr;
}

void avant_ffi_handle_finish_close(int64_t id) {
  if (ffi_handle_borrowed_by_self(id)) {
    fprintf(stderr, "avant runtime: std.ffi.Handle close/finish_close called inside with_ptr on the same thread\n");
    _exit(1);
  }
  AvantFfiHandle *target = NULL;
  pthread_rwlock_rdlock(&g_ffi_handles_rw);
  AvantFfiHandle *h = ffi_handle_find_locked(id);
  if (h) {
    pthread_mutex_lock(&h->mu);
    if (h->closed && !h->finishing) {
      h->finishing = 1;
      target = h;
    }
    pthread_mutex_unlock(&h->mu);
  }
  pthread_rwlock_unlock(&g_ffi_handles_rw);
  if (!target) {
    return;
  }
  pthread_mutex_lock(&target->mu);
  while (target->active > 0) {
    pthread_cond_wait(&target->cv, &target->mu);
  }
  pthread_mutex_unlock(&target->mu);

  pthread_rwlock_wrlock(&g_ffi_handles_rw);
  for (size_t i = 0; i < g_ffi_handles_cap; i++) {
    if (g_ffi_handles[i].id == id) {
      g_ffi_handles[i].id = 0;
      g_ffi_handles[i].h = NULL;
      break;
    }
  }
  pthread_rwlock_unlock(&g_ffi_handles_rw);
  pthread_cond_destroy(&target->cv);
  pthread_mutex_destroy(&target->mu);
  free(target);
}

void *avant_ffi_handle_close(int64_t id) {
  if (ffi_handle_borrowed_by_self(id)) {
    fprintf(stderr, "avant runtime: std.ffi.Handle close() called inside with_ptr() on the same thread\n");
    _exit(1);
  }
  void *ptr = avant_ffi_handle_begin_close(id);
  if (ptr) {
    avant_ffi_handle_finish_close(id);
  }
  return ptr;
}
