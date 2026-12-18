/* C helpers for the FFI fixtures (tests/fixtures/ffi/*.av,
 * tests/cases/test_ffi_llvm.av): every scalar conversion, strings and
 * bytes, opaque pointers, C layouts, callbacks, and structs by value
 * (byval.av, the SysV C ABI). Compiled with `--cc`. */
#define _GNU_SOURCE
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

/* ---- scalars */
int ffi_add_i32(int a, int b) { return a + b; }
int64_t ffi_mul_i64(int64_t a, int64_t b) { return a * b; }
uint64_t ffi_shl_u64(uint64_t a, int n) { return a << n; }
double ffi_scale(double x, double k) { return x * k; }
bool ffi_is_pos(int x) { return x > 0; }
int ffi_bool_to_int(bool b) { return b ? 7 : 3; }
bool ffi_not(bool b) { return !b; }
int ffi_mixed(int a, double b, bool c, int64_t d) { return a + (int)b + (c ? 100 : 0) + (int)d; }

/* ---- strings, bytes, opaque pointers */
int ffi_strlen(const char *s) { return (int)strlen(s); }
const char *ffi_static_str(void) { return "from C"; }
int ffi_bytes_sum(const unsigned char *b, int n) {
  int s = 0;
  for (int i = 0; i < n; i++) s += b[i];
  return s;
}
int ffi_str_at(const char *s, int i) { return (unsigned char)s[i]; }

typedef struct Cell { int v; } Cell;
void *ffi_cell_new(int v) {
  Cell *c = malloc(sizeof(Cell));
  c->v = v;
  return c;
}
int ffi_cell_get(void *p) { return ((Cell *)p)->v; }
void ffi_cell_free(void *p) { free(p); }

/* ---- callbacks */
int ffi_apply(int (*f)(int), int x) { return f(x); }
int ffi_apply2(int (*f)(int, int), int a, int b) { return f(a, b); }
int ffi_count_if(bool (*pred)(int), int n) {
  int c = 0;
  for (int i = 0; i < n; i++) if (pred(i)) c++;
  return c;
}
double ffi_fold(double (*f)(double, double), double seed, int n) {
  double acc = seed;
  for (int i = 0; i < n; i++) acc = f(acc, (double)i);
  return acc;
}
int ffi_repeat(int (*f)(int), int n) {
  int s = 0;
  for (int i = 0; i < n; i++) s += f(i);
  return s;
}
void ffi_each(void (*f)(int), int n) {
  for (int i = 0; i < n; i++) f(i);
}

/* ---- C layouts */
typedef struct Pt { double x; double y; } Pt;
typedef struct Rec {
  int id;
  const char *name;
  bool on;
  Pt at;
  int64_t big;
  void *link;
} Rec;
Rec *ffi_rec_new(int id) {
  Rec *r = calloc(1, sizeof(Rec));
  r->id = id;
  r->at.x = 1.5;
  r->at.y = -2.0;
  r->big = 1;
  return r;
}
int ffi_rec_id(Rec *r) { return r->id; }
const char *ffi_rec_name(Rec *r) { return r->name ? r->name : "(null)"; }
int ffi_rec_name_len(Rec *r) { return r->name ? (int)strlen(r->name) : -1; }
int ffi_rec_on(Rec *r) { return r->on ? 1 : 0; }
double ffi_rec_x(Rec *r) { return r->at.x; }
int64_t ffi_rec_big(Rec *r) { return r->big; }
int ffi_rec_off_name(void) { return (int)offsetof(Rec, name); }
int ffi_rec_off_on(void) { return (int)offsetof(Rec, on); }
int ffi_rec_off_at(void) { return (int)offsetof(Rec, at); }
int ffi_rec_off_big(void) { return (int)offsetof(Rec, big); }
int ffi_rec_off_link(void) { return (int)offsetof(Rec, link); }
int ffi_rec_size(void) { return (int)sizeof(Rec); }
void ffi_rec_free(Rec *r) { free(r); }

/* ---- structs by value (byval.av): the SysV classification of each */
typedef struct P2 { int a; int b; } P2;                /* 8: one INTEGER */
typedef struct V2 { double x; double y; } V2;          /* 16: SSE, SSE */
typedef struct Mix { int a; double d; } Mix;           /* 16: INTEGER, SSE */
typedef struct Tri { int a; int b; int c; } Tri;       /* 12: INTEGER, INTEGER (4 bytes) */
typedef struct Big { int64_t a; int64_t b; int64_t c; } Big; /* 24: MEMORY */
typedef struct Named { int n; const char *s; } Named;  /* 16: INTEGER, INTEGER */
typedef struct Flags { bool a; bool b; int n; } Flags; /* 8: one INTEGER */
typedef struct Q2 { int64_t x; int64_t y; } Q2;        /* 16: INTEGER, INTEGER */

int ffi_p2_sum(P2 p) { return p.a * 10 + p.b; }
P2 ffi_p2_make(int a, int b) { P2 p = {a, b}; return p; }
double ffi_v2_dot(V2 a, V2 b) { return a.x * b.x + a.y * b.y; }
V2 ffi_v2_scale(V2 v, double k) { V2 r = {v.x * k, v.y * k}; return r; }
double ffi_mix(Mix m) { return m.a + m.d; }
Mix ffi_mix_make(int a, double d) { Mix m = {a, d}; return m; }
int ffi_tri(Tri t) { return t.a * 100 + t.b * 10 + t.c; }
Tri ffi_tri_make(int a) { Tri t = {a, a + 1, a + 2}; return t; }
int64_t ffi_big_sum(Big b) { return b.a + b.b * 2 + b.c * 3; }
Big ffi_big_make(int64_t a) { Big b = {a, a * 2, a * 3}; return b; }
int ffi_named(Named n) { return n.n * 1000 + (int)strlen(n.s); }
int ffi_flags(Flags f) { return (f.a ? 100 : 0) + (f.b ? 10 : 0) + f.n; }
/* five integer arguments, then a 16-byte INTEGER pair: one register is
 * left, so the pair goes to memory (the psABI's all-or-nothing rule) */
int64_t ffi_spill(int a, int b, int c, int d, int e, Q2 q, int f) {
  return a + b + c + d + e + q.x * 100 + q.y * 1000 + f * 10000;
}

/* tests/fixtures/ffi/foreign.av: C threads, unknown
 * to Avant, call an Avant callback that allocates; foreign_wait joins them
 * natively (avant_gc_native_begin/end, the ABI for user C that blocks
 * while Avant threads run). */
#include <pthread.h>
#include <sched.h>
void avant_gc_native_begin(void);
void avant_gc_native_end(void);

typedef int32_t (*foreign_cb_t)(int32_t);
static pthread_t foreign_th[8];
static int32_t foreign_bad[8];
static int32_t foreign_n, foreign_rounds;
static foreign_cb_t foreign_cb;

static void *foreign_run(void *arg) {
  intptr_t k = (intptr_t)arg;
  int32_t bad = 0;
  for (int32_t i = 0; i < foreign_rounds; i++) {
    bad += foreign_cb((int32_t)(k * 1000000 + i));
  }
  foreign_bad[k] = bad;
  return NULL;
}

void foreign_start(foreign_cb_t f, int32_t n, int32_t rounds) {
  foreign_cb = f;
  foreign_n = n > 8 ? 8 : n;
  foreign_rounds = rounds;
  for (intptr_t k = 0; k < foreign_n; k++) {
    pthread_create(&foreign_th[k], NULL, foreign_run, (void *)k);
  }
}

int32_t foreign_wait(void) {
  int32_t bad = 0;
  avant_gc_native_begin();
  for (int32_t k = 0; k < foreign_n; k++) {
    pthread_join(foreign_th[k], NULL);
    bad += foreign_bad[k];
  }
  avant_gc_native_end();
  return bad;
}

/* tests/fixtures/ffi/foreign_exit.av: C threads
 * that call an allocating Avant callback and then exit without telling
 * Avant, one wave after another. exit_start starts a wave of N threads and
 * returns (the main thread allocates and collects while they run and
 * exit); exit_join joins them natively. With EXPLICIT the threads register
 * themselves first (avant_gc_register_thread): they are then running, not
 * native, between callbacks and when they exit. Thread exit must
 * unregister them: a thread left in the collector's list after its exit is
 * freed thread-local state, and a later thread on the same (reused) stack
 * registers the same list node again. */
void avant_gc_register_thread(void);
static pthread_t exit_th[8];
static int32_t exit_bad[8];
static int32_t exit_n, exit_rounds, exit_explicit;
static foreign_cb_t exit_cb;

static void *exit_run(void *arg) {
  intptr_t k = (intptr_t)arg;
  int32_t bad = 0;
  if (exit_explicit) {
    avant_gc_register_thread();
  }
  for (int32_t i = 0; i < exit_rounds; i++) {
    bad += exit_cb((int32_t)(k * 1000000 + i));
  }
  exit_bad[k] = bad;
  return NULL;
}

void exit_start(foreign_cb_t f, int32_t n, int32_t rounds, bool explicit_reg) {
  exit_cb = f;
  exit_n = n > 8 ? 8 : n;
  exit_rounds = rounds;
  exit_explicit = explicit_reg;
  for (intptr_t k = 0; k < exit_n; k++) {
    pthread_create(&exit_th[k], NULL, exit_run, (void *)k);
  }
}

int32_t exit_join(void) {
  int32_t bad = 0;
  avant_gc_native_begin();
  for (int32_t k = 0; k < exit_n; k++) {
    pthread_join(exit_th[k], NULL);
    bad += exit_bad[k];
  }
  avant_gc_native_end();
  return bad;
}

/* cscalars.av: every C scalar type as a
 * parameter, a result and a C layout's field. */
int8_t cs_neg_i8(int8_t x) { return (int8_t)-x; }
uint8_t cs_inc_u8(uint8_t x) { return (uint8_t)(x + 1u); }
int16_t cs_neg_i16(int16_t x) { return (int16_t)-x; }
uint16_t cs_dbl_u16(uint16_t x) { return (uint16_t)(x * 2u); }
uint32_t cs_inc_u32(uint32_t x) { return x + 1u; }
float cs_half_f32(float x) { return x / 2.0f; }
double cs_widen_f32(float x) { return (double)x; }
uint32_t cs_max_u32(void) { return 4294967295u; }
int8_t cs_min_i8(void) { return -128; }
double cs_sum(int8_t a, uint8_t b, int16_t c, uint16_t d, uint32_t e, float f) {
  return (double)a + (double)b + (double)c + (double)d + (double)e + (double)f;
}
int32_t cs_byte_sum(const uint8_t *p, int32_t n) {
  int32_t t = 0;
  for (int32_t i = 0; i < n; i++) {
    t += p[i];
  }
  return t;
}

typedef struct CsPix {
  uint8_t r;
  uint8_t g;
  uint16_t w;
  int16_t h;
  int8_t tag;
  uint32_t id;
  float gain;
} CsPix;

CsPix *cs_pix_new(void) { return (CsPix *)calloc(1, sizeof(CsPix)); }
int32_t cs_pix_size(void) { return (int32_t)sizeof(CsPix); }
int32_t cs_pix_off_id(void) { return (int32_t)offsetof(CsPix, id); }
int32_t cs_pix_off_gain(void) { return (int32_t)offsetof(CsPix, gain); }
void cs_pix_fill(CsPix *p) {
  p->r = 250;
  p->g = 7;
  p->w = 65535;
  p->h = -300;
  p->tag = -5;
  p->id = 4000000000u;
  p->gain = 0.25f;
}
/* What C reads back after Avant stored into the fields. */
double cs_pix_total(const CsPix *p) {
  return (double)p->r + (double)p->g + (double)p->w + (double)p->h + (double)p->tag + (double)p->id + (double)p->gain;
}

/* rereg.av: a C thread calls the callback (it
 * registers implicitly, and the callback stores a fresh String in a
 * thread-local root slot registered with avant_gc_add_root), unregisters
 * itself (avant_gc_unregister_thread), waits while the main thread collects,
 * and calls the callback again (it registers again). Unregistering clears the
 * thread's runtime-root slots: before, the slot kept naming the object the
 * main thread's collections had freed, and the second registration's
 * collections read it. */
void avant_gc_unregister_thread(void);
void avant_gc_add_root(void **slot);
static __thread void *rereg_tls_slot;
static pthread_t rereg_th;
static foreign_cb_t rereg_cb;
static int32_t rereg_bad;
static int rereg_phase;

void rereg_hold_tls(void *p) {
  avant_gc_add_root(&rereg_tls_slot);
  rereg_tls_slot = p;
}

static void *rereg_run(void *arg) {
  (void)arg;
  rereg_bad = rereg_cb(0);
  avant_gc_unregister_thread();
  __atomic_store_n(&rereg_phase, 1, __ATOMIC_RELEASE);
  while (__atomic_load_n(&rereg_phase, __ATOMIC_ACQUIRE) != 2) {
    sched_yield();
  }
  rereg_bad += rereg_cb(1);
  avant_gc_unregister_thread();
  return NULL;
}

void rereg_start(foreign_cb_t f) {
  rereg_cb = f;
  rereg_bad = 0;
  __atomic_store_n(&rereg_phase, 0, __ATOMIC_RELEASE);
  pthread_create(&rereg_th, NULL, rereg_run, NULL);
}

void rereg_wait(void) {
  avant_gc_native_begin();
  while (__atomic_load_n(&rereg_phase, __ATOMIC_ACQUIRE) != 1) {
    sched_yield();
  }
  avant_gc_native_end();
}

int32_t rereg_finish(void) {
  __atomic_store_n(&rereg_phase, 2, __ATOMIC_RELEASE);
  avant_gc_native_begin();
  pthread_join(rereg_th, NULL);
  avant_gc_native_end();
  return rereg_bad;
}

/* release.av: a C struct whose String fields Avant
 * stores into and then releases; C keeps a pointer it read from a field
 * (rel_keep) and copies the struct (rel_copy). */
typedef struct RelPos {
  const char *tag;
  int32_t n;
} RelPos;

typedef struct RelHolder {
  const char *name;
  int32_t id;
  void *link;
  RelPos at;
  const char *note;
} RelHolder;

static const char *rel_kept;
static const char rel_c_text[] = "set-by-C";

RelHolder *rel_new(void) { return (RelHolder *)calloc(1, sizeof(RelHolder)); }
void rel_free(RelHolder *h) { free(h); }
void rel_keep(RelHolder *h) { rel_kept = h->name; }
int32_t rel_kept_is(const char *want) { return rel_kept && strcmp(rel_kept, want) == 0; }
void rel_forget(void) { rel_kept = NULL; }
void rel_copy(RelHolder *dst, const RelHolder *src) { *dst = *src; }
void rel_clear(RelHolder *h) { memset(h, 0, sizeof(RelHolder)); }
int32_t rel_name_is(const RelHolder *h, const char *want) { return h->name && strcmp(h->name, want) == 0; }
int32_t rel_note_is(const RelHolder *h, const char *want) { return h->note && strcmp(h->note, want) == 0; }
int32_t rel_name_null(const RelHolder *h) { return h->name == NULL; }
int32_t rel_note_null(const RelHolder *h) { return h->note == NULL; }
int32_t rel_tag_null(const RelHolder *h) { return h->at.tag == NULL; }
void rel_set_c_name(RelHolder *h) { h->name = rel_c_text; }
int32_t rel_name_is_c(const RelHolder *h) { return h->name == rel_c_text; }
int32_t rel_name_len(const RelHolder *h) { return h->name ? (int32_t)strlen(h->name) : -1; }

/* User C that registers root slots opens its own
 * frame first (rg_good); rg_bad registers one on whatever frame is
 * innermost (its Avant caller's stack record), which the runtime refuses
 * with a message instead of growing a stack array. */
void avant_gc_enter(void);
void avant_gc_leave(void);
void *avant_gc_root_begin(uint32_t count);
int32_t rg_good(const char *s) {
  void ***slots;
  avant_gc_enter();
  slots = (void ***)avant_gc_root_begin(1);
  slots[0] = (void **)&s;
  avant_gc_leave();
  return s != NULL;
}
int32_t rg_bad(const char *s) {
  void ***slots = (void ***)avant_gc_root_begin(40);
  slots[0] = (void **)&s;
  return s != NULL;
}

/* ---- buf_stale.av: a pointer from avant_buf_bytes
 * kept across a growth of its Buf names storage the growth replaced.
 * bs_keep keeps the pointer; bs_read_kept reads through it only under
 * AVANT_GC_VERIFY=1 (where the verifier promises to catch it: the old
 * storage is PROT_NONE until the next collection, the read faults, is
 * reported, and the handler opens the storage and lets the read go on);
 * elsewhere the read would be undefined, so it is skipped. Either way it
 * returns 1, so the program prints the same everywhere. */
#include <stdio.h>
uint8_t *avant_buf_bytes(void *buf);
static volatile uint8_t *bs_kept;
int32_t bs_keep(void *buf) {
  bs_kept = avant_buf_bytes(buf);
  return bs_kept ? bs_kept[0] : -1;
}
int32_t bs_fresh(void *buf) {
  uint8_t *p = avant_buf_bytes(buf);
  return p ? p[0] : -1;
}
int32_t bs_read_kept(void) {
  const char *v = getenv("AVANT_GC_VERIFY");
  if (bs_kept && v && v[0] == '1') {
    (void)bs_kept[0];
  }
  return 1;
}

/* ---- release_reuse.av: C frees a struct Avant
 * stored into without a `release`, and the next struct lands at the same
 * address. A one-slot allocator makes the reuse certain: rr_new always
 * returns the same zeroed memory; rr_free forgets it. rr_keep keeps the
 * name C read, as C code that took ownership of it would. */
static RelHolder rr_slot;
RelHolder *rr_new(void) {
  memset(&rr_slot, 0, sizeof rr_slot);
  return &rr_slot;
}
void rr_free(RelHolder *h) { (void)h; }
static const char *rr_kept;
void rr_keep(RelHolder *h) { rr_kept = h->name; }
int32_t rr_kept_is(const char *want) { return rr_kept && strcmp(rr_kept, want) == 0; }
void rr_set_c_name(RelHolder *h) { h->name = rel_c_text; }

/* ---- stall.av: user C that blocks without
 * avant_gc_native_begin/end. st_block marks that it has started, then
 * sleeps MS milliseconds in the running state, so a collection's
 * handshake waits for it the whole time; under AVANT_GC_VERIFY=1 the
 * handshake reports it after AVANT_GC_VERIFY_STALL_MS and keeps waiting. */
#include <stdatomic.h>
#include <time.h>
int nanosleep(const struct timespec *req, struct timespec *rem);
static atomic_int st_started;
int32_t st_block(int32_t ms) {
  struct timespec ts;
  ts.tv_sec = ms / 1000;
  ts.tv_nsec = (long)(ms % 1000) * 1000000L;
  atomic_store(&st_started, 1);
  while (nanosleep(&ts, &ts) != 0) {
  }
  return ms;
}
int32_t st_started_now(void) { return atomic_load(&st_started); }

/* ---- held_caps.av: C keeps pointers into 400 large
 * Bufs' storage, and one collection frees them all. hc_read reads through
 * the pointers FROM to TO, only under AVANT_GC_VERIFY=1 (where every freed
 * run is held PROT_NONE until the next collection, so each read faults and
 * is reported; once only the first 256 runs were held, and the rest
 * were reused unchecked); it returns how many it went over. */
static volatile uint8_t *hc_p[400];
int32_t hc_keep(void *buf, int32_t i) {
  hc_p[i] = avant_buf_bytes(buf);
  return hc_p[i][0];
}
int32_t hc_read(int32_t from, int32_t to) {
  const char *v = getenv("AVANT_GC_VERIFY");
  int32_t n = 0;
  for (int32_t i = from; i < to; i++) {
    if (v && v[0] == '1') {
      (void)hc_p[i][100];
    }
    n++;
  }
  return n;
}

/* ---- exit_inside.av: C threads that exit inside an
 * Avant callback. Each thread calls the callback, which calls
 * ox_exit_here: it opens a frame of its own (avant_gc_enter) with a large
 * root array (avant_gc_root_begin, 1 MiB of slots, each filled with a
 * slot that holds NULL, so the pages are resident) and calls pthread_exit
 * with the frame still on its chain. ox_run runs N such threads one after
 * another and returns how much the resident set grew, in KiB: the frames
 * leaked before the fix (64 MiB for 64 threads); the exit frees them. */
#include <stdio.h>
void avant_gc_enter(void);
static foreign_cb_t ox_cb;
#define OX_SLOTS 131072
static long ox_rss_kb(void) {
  long size = 0, res = 0;
  FILE *f = fopen("/proc/self/statm", "r");
  if (f) {
    if (fscanf(f, "%ld %ld", &size, &res) != 2) {
      res = 0;
    }
    fclose(f);
  }
  return res * 4;
}
int32_t ox_exit_here(int32_t k) {
  static void *nothing = NULL;
  void ***slots;
  (void)k;
  avant_gc_enter();
  slots = (void ***)avant_gc_root_begin(OX_SLOTS);
  for (int32_t i = 0; i < OX_SLOTS; i++) {
    slots[i] = &nothing;
  }
  pthread_exit(NULL);
  return 0;
}
static void *ox_thread(void *arg) {
  (void)ox_cb((int32_t)(intptr_t)arg);
  return NULL;
}
int32_t ox_run(foreign_cb_t f, int32_t n) {
  long before;
  ox_cb = f;
  /* One thread first, so the C heap's arenas and the thread cache exist
   * before the measurement starts. */
  for (int32_t k = 0; k <= n; k++) {
    pthread_t th;
    if (k == 1) {
      before = ox_rss_kb();
    }
    avant_gc_native_begin();
    pthread_create(&th, NULL, ox_thread, (void *)(intptr_t)k);
    pthread_join(th, NULL);
    avant_gc_native_end();
  }
  return (int32_t)(ox_rss_kb() - before);
}

/* ---- stack_guard.av: a SIGSEGV handler on an
 * alternate stack that says where the fault was against the faulting
 * thread's stack: in its guard page (the overflow was caught there), or
 * past it (a frame larger than the guard stepped over it). It ends the
 * program with status 42. ffi_guard_install() is called on the thread
 * that will overflow, and reads that thread's stack bounds there: the
 * handler only compares (pthread_getattr_np allocates and reads
 * /proc/self/maps for the main thread, which a signal handler must not
 * do). */
static uintptr_t ffi_guard_lo;
static size_t ffi_guard_size;

static void ffi_guard_on_segv(int sig, siginfo_t *si, void *ctx) {
  (void)sig;
  (void)ctx;
  uintptr_t f = (uintptr_t)si->si_addr, l = ffi_guard_lo;
  size_t guard = ffi_guard_size;
  const char *msg = "fault inside the stack or above it\n";
  if (f >= l - guard && f < l) {
    msg = "fault in the guard page\n";
  } else if (f < l - guard) {
    msg = "fault PAST the guard page: the guard was skipped\n";
  }
  ssize_t w = write(2, msg, strlen(msg));
  (void)w;
  _exit(42);
}

void ffi_guard_install(void) {
  pthread_attr_t a;
  void *lo = 0;
  size_t size = 0, guard = 0;
  if (pthread_getattr_np(pthread_self(), &a) == 0) {
    pthread_attr_getstack(&a, &lo, &size);
    pthread_attr_getguardsize(&a, &guard);
    pthread_attr_destroy(&a);
  }
  ffi_guard_lo = (uintptr_t)lo;
  ffi_guard_size = guard;
  stack_t ss;
  ss.ss_sp = malloc(1 << 16);
  ss.ss_size = 1 << 16;
  ss.ss_flags = 0;
  sigaltstack(&ss, 0);
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_sigaction = ffi_guard_on_segv;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
  sigaction(SIGSEGV, &sa, 0);
  sigaction(SIGBUS, &sa, 0);
}

/* opt_refs.av: an optional reference is one
 * pointer at the C boundary, nil as NULL. One trio per kind, because a C
 * name is bound with one signature. */
#define FFI_OPT_TRIO(k) \
  void *ffi_opt_null_##k(void) { return NULL; } \
  void *ffi_opt_same_##k(void *p) { return p; } \
  long ffi_opt_is_null_##k(void *p) { return p == NULL; }
FFI_OPT_TRIO(s)
FFI_OPT_TRIO(b)
FFI_OPT_TRIO(a)
FFI_OPT_TRIO(h)
FFI_OPT_TRIO(u)
FFI_OPT_TRIO(k)
FFI_OPT_TRIO(j)

/* empty_end.av: an object with no payload at
 * the last word of the heap's highest block. With avant_alloc's guard
 * (a 0-byte request takes one word) removed, the object's payload
 * address there is the first address past the committed heap; a young
 * collection copies the object and, when its copy finds a free block
 * without committing a new chunk, the fix-up leaves every reference to
 * it naming the old copy (splus_new_addr returns an address at or past
 * the committed range unchanged). The steps:
 *   1. objects allocated in mature space, kept on a chain, until the
 *      mature cursor has left four blocks free in its 4 MiB chunk (a
 *      fresh chunk's blocks are taken lowest first, so they are its last
 *      four);
 *   2. young 16-byte objects, dropped, until the young cursor is in the
 *      chunk's last block; a young collection, which frees the four
 *      blocks; then the same objects again until the young cursor is in
 *      the last block with exactly one word left (a 24-byte one shifts
 *      the parity once): freed blocks are taken last freed first, so
 *      other blocks of the four are still free then;
 *   3. avant_alloc(0, bytes): without the guard it takes that word; with
 *      it the object takes two words elsewhere. It is stored in a rooted
 *      holder and a young collection runs.
 * Returned, packed: bit 0..15 how many times step 3's position was
 * reached, 16..31 empty objects whose payload was not one word, 32..47
 * ones whose payload address was a block's first address, 48..62 ones the
 * holder no longer named as an object after the collection. */
typedef struct FfiHeader {
  uint32_t size;
  uint16_t type_id;
  uint16_t flags;
} FfiHeader;
void *avant_alloc(uint64_t nbytes, uint32_t type_id);
void avant_alloc_in_mature(int32_t on);
void avant_gc_add_root(void **slot);
void avant_gc_collect_young(void);
void avant_gc_collect(void);
void avant_barrier(void *obj);
int avant_is_heap(void *payload);
#define FFI_TYPE_PTRS 65535u
#define FFI_BLOCK ((uintptr_t)32768)
#define FFI_CHUNK ((uintptr_t)4 << 20)
#define FFI_FLAG_FORWARDED 4u
static __thread void *ffi_ee_keep;
static __thread void *ffi_ee_chain;
static __thread int ffi_ee_rooted;

static uintptr_t ffi_ee_block(void *payload) {
  return (((uintptr_t)payload - 8) % FFI_CHUNK) / FFI_BLOCK;
}

static uintptr_t ffi_ee_rest(void *payload, uintptr_t total) {
  return FFI_BLOCK - (((uintptr_t)payload - 8) % FFI_BLOCK) - total;
}

/* Young 16-byte objects, dropped, until one lies in block LAST of its
 * chunk (WORD 0), or until the cursor there has one word left (WORD 1). */
static int ffi_ee_young_to(uintptr_t last, int word) {
  int i;
  for (i = 0; i < 6 * 2048; i++) {
    void *p = avant_alloc(8, 0);
    uintptr_t rest;
    if (ffi_ee_block(p) != last) {
      continue;
    }
    if (!word) {
      return 1;
    }
    rest = ffi_ee_rest(p, 16);
    if (rest % 16 == 0 && rest >= 32) {
      p = avant_alloc(16, 0);
      if (ffi_ee_block(p) != last) {
        continue;
      }
      rest = ffi_ee_rest(p, 24);
    }
    if (rest == 8) {
      return 1;
    }
  }
  return 0;
}

int64_t ffi_empty_end(int64_t rounds) {
  int64_t reached = 0, nonword = 0, atblock = 0, stale = 0;
  int64_t r;
  uintptr_t last = FFI_CHUNK / FFI_BLOCK - 1;
  if (!ffi_ee_rooted) {
    avant_gc_add_root(&ffi_ee_keep);
    avant_gc_add_root(&ffi_ee_chain);
    ffi_ee_rooted = 1;
  }
  ffi_ee_keep = avant_alloc(64 * sizeof(void *), FFI_TYPE_PTRS);
  /* The guard itself, wherever the cursor is. */
  {
    void *e = avant_alloc(0, 0);
    if (((FfiHeader *)e - 1)->size != 8) {
      nonword++;
    }
  }
  for (r = 0; r < rounds && r < 60; r++) {
    int i;
    int at = 0;
    /* Step 1: 2,048-byte objects (16 to a block), each naming the one
     * before, until one ends the fifth block from the chunk's end. */
    avant_alloc_in_mature(1);
    for (i = 0; i < 16 * 300 && !at; i++) {
      void **f = (void **)avant_alloc(2040, FFI_TYPE_PTRS);
      f[0] = ffi_ee_chain;
      ffi_ee_chain = f;
      at = ffi_ee_block(f) == last - 4 && ffi_ee_rest(f, 2048) == 0;
    }
    avant_alloc_in_mature(0);
    /* Step 2. */
    if (!at || !ffi_ee_young_to(last, 0)) {
      continue;
    }
    avant_gc_collect_young();
    if (!ffi_ee_young_to(last, 1)) {
      continue;
    }
    reached++;
    /* Step 3. */
    {
      void **keep;
      void *e = avant_alloc(0, 0);
      void *e2;
      if (((FfiHeader *)e - 1)->size != 8) {
        nonword++;
      }
      if ((uintptr_t)e % FFI_BLOCK == 0) {
        atblock++;
      }
      keep = (void **)ffi_ee_keep;
      keep[r] = e;
      avant_barrier(keep);
      avant_gc_collect_young();
      keep = (void **)ffi_ee_keep;
      e2 = keep[r];
      if (!avant_is_heap(e2) || (((FfiHeader *)e2 - 1)->flags & FFI_FLAG_FORWARDED)) {
        stale++;
      }
    }
  }
  ffi_ee_chain = NULL;
  return reached | (nonword << 16) | (atblock << 32) | (stale << 48);
}

/* field_rule.av: the field rule's
 * check. A reference-typed field holds null, an exact start or a static
 * address, never an address inside an object (runtime/avant_gc_internal.h
 * states the rule and what relies on it). A rooted pointer buffer names a
 * second one by its start, which is allowed; with BRK set its next slot
 * is given an address two words into that object, which only C can
 * store, and a young collection is asked for (then, in the breaking
 * form, a full one: with the nursery off no young one runs). Under
 * AVANT_GC_VERIFY=1 the
 * verifier reads the field before the collection traces it and stops the
 * program with "field rule" and the holder; without the verifier the
 * breaking form is never run (a trace that reads a header right before
 * that address reads the object's own words). Returns 1 when the holder's
 * first slot still names a heap object after the collection. */
static __thread void *ffi_fr_holder;
static __thread int ffi_fr_rooted;

int64_t ffi_field_rule(int64_t brk) {
  void **h;
  void **t;
  if (!ffi_fr_rooted) {
    avant_gc_add_root(&ffi_fr_holder);
    ffi_fr_rooted = 1;
  }
  ffi_fr_holder = avant_alloc(4 * sizeof(void *), FFI_TYPE_PTRS);
  t = (void **)avant_alloc(4 * sizeof(void *), FFI_TYPE_PTRS);
  h = (void **)ffi_fr_holder;
  h[0] = t;
  if (brk) {
    h[1] = (void *)(t + 2);
  }
  avant_barrier(h);
  avant_gc_collect_young();
  if (brk) {
    /* With the nursery off no young collection runs: the full one's
     * verification reads the field. */
    avant_gc_collect();
  }
  h = (void **)ffi_fr_holder;
  return h[0] != NULL && avant_is_heap(h[0]);
}

/* rem_invariant.av: a store of V into the
 * first reference word of HOLDER (a class instance whose first field is a
 * reference), behind avant_barrier when BARRIER is set and with no barrier
 * otherwise, which only C can do. A holder that is mature and not
 * remembered then names a young object: the state AVANT_GC_VERIFY=1's
 * check of the generational invariant reports at the next young
 * collection, even while a root names the holder (and the collection's
 * trace therefore repairs it). Returns 1. */
void avant_barrier(void *obj);

int64_t ffi_rem_store(void *holder, void *v, int64_t barrier) {
  if (barrier) {
    avant_barrier(holder);
  }
  *(void **)holder = v;
  return 1;
}

/* late_starts.av: the late start bits. An
 * object generated code's inline path allocated has no start bit until
 * something needs it (runtime/avant_gc_alloc.c, "Late start bits"), and
 * only C can hold what needs it across a collection on purpose: an
 * address inside such an object in a root slot. ffi_late_inside roots the
 * address of OBJ's payload word WORD (a registered thread-local slot, as
 * a runtime-held reference), runs a young collection, and reads the word
 * back through the slot: the collection must find the object by that
 * address (its block's start bits are built then), keep it alive, and
 * rewrite the slot when it moves the object. Returns the word, or -1
 * when it reads differently after the collection. ffi_late_is_heap asks
 * avant_is_heap of the object's start outside any collection (a lookup
 * that builds the bits on the spot); ffi_late_pinned pins the object,
 * returns how many pins that added and unpins it (a pin of an address
 * the lookup does not find is ignored: 0). ffi_late_pin_collect pins the
 * object across a young collection, which therefore promotes it where it
 * lies (a pinned object's block stays in place), and asks avant_is_heap
 * of it afterwards: a survivor left in place has its start bit when the
 * collection has ended. */
static __thread void *ffi_late_slot;
static __thread int ffi_late_rooted;

int64_t ffi_late_inside(void *obj, int64_t word) {
  int64_t before;
  int64_t after;
  if (!ffi_late_rooted) {
    avant_gc_add_root(&ffi_late_slot);
    ffi_late_rooted = 1;
  }
  ffi_late_slot = (int64_t *)obj + word;
  before = *(int64_t *)ffi_late_slot;
  avant_gc_collect_young();
  after = *(int64_t *)ffi_late_slot;
  ffi_late_slot = NULL;
  return after == before ? after : -1;
}

int64_t ffi_late_is_heap(void *obj) {
  return avant_is_heap(obj);
}

void avant_pin(void *payload);
void avant_unpin(void *payload);
int64_t avant_pin_count(void);

int64_t ffi_late_pin_collect(void *obj) {
  int64_t ok;
  avant_pin(obj);
  avant_gc_collect_young();
  ok = avant_is_heap(obj);
  avant_unpin(obj);
  return ok;
}

int64_t ffi_late_pinned(void *obj) {
  int64_t before = (int64_t)avant_pin_count();
  int64_t n;
  avant_pin(obj);
  n = (int64_t)avant_pin_count() - before;
  avant_unpin(obj);
  return n;
}

/* proof_oracle.av and complete.av: what
 * only C can do to the proof that the old heap is unchanged, and what a
 * program cannot read of the collector otherwise.
 *
 * ffi_proof_store stores V into the first reference word of HOLDER (a
 * class instance whose first field is a reference): MODE 0 after
 * avant_barrier on the holder, the order every store has (the barrier's
 * slow call logs what the holder held before the store); MODE 1 before
 * it; MODE 2 with no barrier at all. Under AVANT_GC_VERIFY=1 the two last
 * stop the program when the store overwrites a reference the holder held
 * at the last full collection: MODE 1 at the barrier ("a store came
 * before its barrier"), MODE 2 at the next full collection or the
 * program's exit ("a reference was overwritten with no barrier before
 * the store"). Returns 1.
 *
 * ffi_gc_count gives one of the collector's public counters
 * (avant_gc_stats): 0 the full collections, 1 the young ones, 2 the bytes
 * the last collection found live, 3 the heap's high-water mark. */
typedef struct {
  uint64_t collections;
  uint64_t young_collections;
  uint64_t full_collections;
  uint64_t allocated_bytes;
  uint64_t copied_bytes;
  uint64_t live_bytes;
  uint64_t peak_heap;
} FfiGcStats;
void avant_gc_stats(FfiGcStats *out);

int64_t ffi_proof_store(void *holder, void *v, int64_t mode) {
  if (mode == 0) {
    avant_barrier(holder);
  }
  *(void **)holder = v;
  if (mode == 1) {
    avant_barrier(holder);
  }
  return 1;
}

int64_t ffi_gc_count(int64_t which) {
  FfiGcStats st;
  avant_gc_stats(&st);
  return (int64_t)(which == 0   ? st.full_collections
                   : which == 1 ? st.young_collections
                   : which == 3 ? st.peak_heap
                                : st.live_bytes);
}

/* complete.av: C pins S (a root the program does not hold) and keeps its
 * address, then gives the pin back. A pinned object does not move, so the
 * address stays true. */
void avant_pin(void *payload);
void avant_unpin(void *payload);
static void *ffi_pin_kept;

int64_t ffi_pin_keep(void *s) {
  ffi_pin_kept = s;
  avant_pin(s);
  return 1;
}

int64_t ffi_unpin_kept(void) {
  if (ffi_pin_kept) {
    avant_unpin(ffi_pin_kept);
    ffi_pin_kept = NULL;
  }
  return 1;
}

/* frame_layout.av: generated code keeps its root words in its frame
 * record and links a record inline when the thread already has one.
 * fl_leave calls avant_gc_leave with no avant_gc_enter of its own: the
 * innermost frame is its Avant caller's record, which the runtime refuses
 * with a message (it would otherwise put that record, whose words are the
 * caller's locals, on the thread's free list). fl_inline_bottom links a
 * record laid out as generated code lays it out, { prev, desc } and one
 * root word, as the bottom of the thread's chain (no frame below it, as
 * if a function that is not a thread's first frame ran first) and asks
 * for a collection: the checked mode stops the program before it
 * collects; the chain is put back after it. */
void avant_gc_collect(void);
struct AvantGcFrame;
extern __thread struct AvantGcFrame *avant_gc_top;

int64_t fl_leave(void) {
  avant_gc_leave();
  return 1;
}

int64_t fl_inline_bottom(void) {
  void *rec[3];
  struct AvantGcFrame *saved = avant_gc_top;
  rec[0] = NULL;
  rec[1] = (void *)(uintptr_t)3; /* inline map: word 0 is a root word */
  rec[2] = NULL;
  avant_gc_top = (struct AvantGcFrame *)rec;
  avant_gc_collect();
  avant_gc_top = saved;
  return 1;
}

/* c_strings.av: strings C hands to the program. A static buffer C writes
 * again on the next call, a buffer C frees, a struct with a string
 * returned by value, a C field and a callback's argument. */
static char cs_buf[32];
const char *cs_next(int n) {
  snprintf(cs_buf, sizeof cs_buf, "call-%d", n);
  return cs_buf;
}
static char *cs_owned;
const char *cs_fresh(void) {
  cs_owned = strdup("freed-by-C-later");
  return cs_owned;
}
void cs_free(void) {
  memset(cs_owned, 'x', strlen(cs_owned));
  free(cs_owned);
  cs_owned = NULL;
}
typedef struct CsPair { int n; const char *s; } CsPair;
CsPair cs_pair(void) {
  CsPair p = { 5, cs_buf };
  snprintf(cs_buf, sizeof cs_buf, "pair-text");
  return p;
}
typedef struct CsHold { const char *name; int64_t id; } CsHold;
static CsHold cs_hold = { "held-name", 9 };
CsHold *cs_holder(void) { return &cs_hold; }
void cs_rename(const char *s) { cs_hold.name = s; }
typedef void (*cs_cb)(const char *);
void cs_call(cs_cb f) {
  snprintf(cs_buf, sizeof cs_buf, "cb-arg");
  f(cs_buf);
  snprintf(cs_buf, sizeof cs_buf, "cb-changed");
}

/* c_views.av: what C sees of a string view. */
int64_t cv_len(const char *s) { return (int64_t)strlen(s); }
int64_t cv_before(const char *s) { return (int64_t)(unsigned char)s[-1]; }
typedef struct CvPair { int64_t n; const char *s; } CvPair;
int64_t cv_pair_len(CvPair p) { return (int64_t)strlen(p.s) + p.n; }
typedef struct CvHold { const char *name; int64_t id; } CvHold;
static CvHold cv_hold;
CvHold *cv_holder(void) { return &cv_hold; }
int64_t cv_held_len(void) { return cv_hold.name ? (int64_t)strlen(cv_hold.name) : -1; }
typedef const char *(*cv_give_t)(void);
int64_t cv_take(cv_give_t f) { return (int64_t)strlen(f()); }

/* pointers.av: C arrays read and written through a pointer, p[i]. */
static int32_t pt_ints[4] = { 10, -20, 30, -40 };
int32_t *pt_ints_at(void) { return pt_ints; }
int64_t pt_ints_sum(const int32_t *p, int n) {
  int64_t s = 0;
  for (int i = 0; i < n; i++) {
    s += p[i];
  }
  return s;
}
static int64_t pt_longs[2] = { 1LL << 40, -7 };
int64_t *pt_longs_at(void) { return pt_longs; }
static uint8_t pt_bytes[5] = { 0, 1, 127, 128, 255 };
uint8_t *pt_bytes_at(void) { return pt_bytes; }
int pt_bytes_sum(const uint8_t *p, int n) {
  int s = 0;
  for (int i = 0; i < n; i++) {
    s += p[i];
  }
  return s;
}
static int8_t pt_sbytes[3] = { -128, 0, 127 };
int8_t *pt_sbytes_at(void) { return pt_sbytes; }
static uint16_t pt_shorts[2] = { 65535, 7 };
uint16_t *pt_shorts_at(void) { return pt_shorts; }
static float pt_floats[2] = { 1.5f, -0.25f };
float *pt_floats_at(void) { return pt_floats; }
static double pt_doubles[2] = { 2.5, 1e10 };
double *pt_doubles_at(void) { return pt_doubles; }
static uint64_t pt_wide[1] = { 18446744073709551615ULL };
uint64_t *pt_wide_at(void) { return pt_wide; }
static bool pt_flags[2] = { true, false };
bool *pt_flags_at(void) { return pt_flags; }
typedef struct PtPair { int32_t a; int32_t b; } PtPair;
static PtPair pt_p0 = { 1, 2 };
static PtPair pt_p1 = { 3, 4 };
static PtPair *pt_pairs[3] = { &pt_p0, NULL, &pt_p1 };
PtPair **pt_pairs_at(void) { return pt_pairs; }
int pt_pair_null(int i) { return pt_pairs[i] == NULL; }
/* pointers.av: the C sizes L.size must equal. */
typedef struct PtMixed { int8_t a; double b; int16_t c; } PtMixed;
typedef struct PtNest { PtPair p; uint8_t x; } PtNest;
typedef struct PtRefs { const char *s; bool f; void *v; float g; } PtRefs;
int64_t pt_sizeof(int which) {
  switch (which) {
  case 0: return (int64_t)sizeof(PtPair);
  case 1: return (int64_t)sizeof(PtMixed);
  case 2: return (int64_t)sizeof(PtNest);
  default: return (int64_t)sizeof(PtRefs);
  }
}
/* pointers.av: out-parameters C writes through (&x). */
int pt_out_int(int32_t *out) {
  *out = *out + 41;
  return 1;
}
int pt_out_pair(PtPair **out, int which) {
  *out = which ? &pt_p1 : NULL;
  return which;
}
void pt_out_u8(uint8_t *b) { *b = (uint8_t)(*b * 2); }
void pt_out_f32(float *f) { *f = *f / 2; }
int64_t pt_out_two(int64_t *a, double *d) {
  *a = 7;
  *d = 0.5;
  return 3;
}
int pt_names(char **argv, void **slots) { return argv != NULL && slots != NULL; }
/* pointers.av: bytes with a length, a NUL among them (from_c). */
static const uint8_t pt_blob_bytes[5] = { 'a', 'b', 0, 'c', 'd' };
const uint8_t *pt_blob(void) { return pt_blob_bytes; }
const char *pt_none(void) { return NULL; }
/* pointers.av: fixed arrays inside a layout (T[N]). */
typedef struct PtReply {
  int type;
  long long integer;
  double dval;
  size_t len;
  char *str;
  char vtype[4];
  size_t elements;
  struct PtReply **element;
} PtReply;
static PtReply pt_reply = { 1, 7, 0.0, 3, "abc", "txt", 2, NULL };
PtReply *pt_reply_at(void) { return &pt_reply; }
typedef struct PtErr { uint32_t domain; uint32_t code; char message[504]; } PtErr;
static PtErr pt_err = { 1, 2, "bad json at 3" };
PtErr *pt_err_at(void) { return &pt_err; }
typedef struct PtGrid { int32_t cells[3]; PtPair pairs[2]; uint8_t tail; } PtGrid;
static PtGrid pt_grid = { { 1, 2, 3 }, { { 5, 6 }, { 7, 8 } }, 9 };
PtGrid *pt_grid_at(void) { return &pt_grid; }
int64_t pt_grid_sum(const PtGrid *g) {
  return g->cells[0] + g->cells[1] + g->cells[2] + g->pairs[0].a + g->pairs[0].b + g->pairs[1].a + g->pairs[1].b + g->tail;
}
int64_t pt_sizeof_arrays(int which) {
  switch (which) {
  case 0: return (int64_t)sizeof(PtReply);
  case 1: return (int64_t)sizeof(PtErr);
  case 2: return (int64_t)offsetof(PtReply, elements);
  default: return (int64_t)sizeof(PtGrid);
  }
}
/* pointers.av: one allocator for every layout (p.as(T), Ptr(T) as void *). */
void pt_free(void *p) { free(p); }
int pt_is_null(const void *p) { return p == NULL; }

/* tests/fixtures/ffi/stack_overflow_thread.av: a C thread Avant did not
 * start calls an Avant callback that recurses too deep; the main thread
 * waits natively for it (the process ends inside the thread). */
typedef int64_t (*so_cb_t)(int64_t);
static so_cb_t so_cb;
static int64_t so_got;
static void *so_run(void *arg) {
  (void)arg;
  so_got = so_cb(100000000);
  return NULL;
}
int64_t so_call_on_thread(so_cb_t f) {
  pthread_t t;
  so_cb = f;
  if (pthread_create(&t, NULL, so_run, NULL) != 0) {
    return -1;
  }
  avant_gc_native_begin();
  pthread_join(t, NULL);
  avant_gc_native_end();
  return so_got;
}

/* tests/cases/test_crash_cleanup.av: faults in C code. crash_write_null
 * writes through a null pointer (k words past it); crash_bus reads a
 * shared mapping of an empty file, which has no page behind it (a bus
 * error). */
int64_t crash_write_null(int64_t k) {
  volatile int64_t *p = (volatile int64_t *)(uintptr_t)(k * 8);
  *p = 1;
  return 0;
}
/* An integer division by zero (SIGFPE), an instruction the processor
 * refuses (SIGILL) and abort() (SIGABRT), each in C code. */
int64_t crash_div(int64_t k) {
  volatile int64_t z = k;
  return 7 / z;
}
int64_t crash_ill(void) {
  __builtin_trap();
  return 0;
}
int64_t crash_abort(void) {
  abort();
  return 0;
}
/* tests/cases/test_crash_cleanup.av: a crash while a task is starting a
 * child. crash_fork_hold registers a fork handler that runs in the parent
 * after each fork, before fork returns to the runtime: the child exists
 * and the runtime has not yet recorded its pid. The handler counts itself
 * (crash_fork_held) and waits natively for crash_fork_go (twenty seconds
 * at most); it then leaves native, says it is ready, stays a while
 * longer (crash_fork_stay) and returns. crash_fork_go waits, in C, until
 * both handlers are ready, and the program crashes as soon as it returns:
 * from the go to the crash no thread allocates, so no collection is
 * requested while a handler leaves native (a handler that left native
 * while a collection waited for the crashing thread would never return,
 * and its child would be recorded after the program ended). A crash in a
 * task comes from crash_fork_null_on_fire, which the task calls before
 * the go: it waits natively for crash_fork_fire, leaves native and
 * writes through a null pointer; the main thread then waits natively in
 * crash_fork_wait until the process ends. */
static volatile int crash_fork_n;
static volatile int crash_fork_ready_n;
static volatile int crash_fork_go_flag;
static volatile int crash_fork_fire_flag;
static volatile int crash_fork_armed_flag;
static const struct timespec crash_fork_tick = {0, 1000 * 1000};
static const struct timespec crash_fork_stay = {0, 500 * 1000 * 1000};
static void crash_fork_until(volatile int *flag, int want) {
  int i;
  for (i = 0; i < 20000 && __atomic_load_n(flag, __ATOMIC_SEQ_CST) < want; i++) {
    nanosleep(&crash_fork_tick, NULL);
  }
}
static void crash_fork_parent(void) {
  avant_gc_native_begin();
  __atomic_add_fetch(&crash_fork_n, 1, __ATOMIC_SEQ_CST);
  crash_fork_until(&crash_fork_go_flag, 1);
  avant_gc_native_end();
  __atomic_add_fetch(&crash_fork_ready_n, 1, __ATOMIC_SEQ_CST);
  nanosleep(&crash_fork_stay, NULL);
}
int64_t crash_fork_hold(void) {
  return pthread_atfork(NULL, crash_fork_parent, NULL);
}
int64_t crash_fork_held(void) {
  return __atomic_load_n(&crash_fork_n, __ATOMIC_SEQ_CST);
}
int64_t crash_fork_go(void) {
  __atomic_store_n(&crash_fork_go_flag, 1, __ATOMIC_SEQ_CST);
  crash_fork_until(&crash_fork_ready_n, 2);
  return 0;
}
int64_t crash_fork_null_on_fire(void) {
  avant_gc_native_begin();
  __atomic_store_n(&crash_fork_armed_flag, 1, __ATOMIC_SEQ_CST);
  crash_fork_until(&crash_fork_fire_flag, 1);
  avant_gc_native_end();
  return crash_write_null(0);
}
int64_t crash_fork_armed(void) {
  return __atomic_load_n(&crash_fork_armed_flag, __ATOMIC_SEQ_CST);
}
int64_t crash_fork_fire(void) {
  __atomic_store_n(&crash_fork_fire_flag, 1, __ATOMIC_SEQ_CST);
  return 0;
}
int64_t crash_fork_wait(void) {
  avant_gc_native_begin();
  crash_fork_until(&crash_fork_go_flag, 2);
  avant_gc_native_end();
  return 0;
}
int64_t crash_bus(void) {
  char path[4096];
  const char *base = getenv("TMPDIR");
  volatile char *m;
  int fd;
  snprintf(path, sizeof path, "%s/crash-bus-XXXXXX", base && base[0] ? base : "/tmp");
  fd = mkstemp(path);
  if (fd < 0) {
    return -1;
  }
  unlink(path);
  m = (volatile char *)mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, 0);
  if (m == (volatile char *)MAP_FAILED) {
    return -1;
  }
  return m[0];
}

/* ---- the C library's count of the bytes malloc has handed out and not
 * had back (task_c_memory.av): what a program's C memory holds. */
#include <malloc.h>
int64_t ffi_malloc_in_use(void) { return (int64_t)mallinfo2().uordblks; }

/* thread_c_memory.av: malloc makes no more arenas (M_ARENA_MAX 1), so
 * the count above does not also read the bookkeeping of the arenas the
 * C library makes for threads that contend: more of them when more
 * threads meet, which moved the count by up to twice its usual growth
 * from run to run. */
void ffi_malloc_one_arena(void) { (void)mallopt(M_ARENA_MAX, 1); }
