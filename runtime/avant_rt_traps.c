#include "avant_rt.h"
#include "avant_gc.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

/* Language traps and checked arithmetic (the safety floor).
 * Moved out of avant_rt.c with the collector's split: these are
 * self-contained (print and exit) and share no collector state. */

/* Every trap flushes the program's stdout
 * first, so the output a program printed before the trap comes before
 * its message, prints "avant runtime: WHAT", then " at FILE:LINE:COL"
 * when the site is known, and exits with status 1. Generated code calls
 * the _at form of each trap, which takes the site's text as its last
 * argument (one noreturn call in the cold block, as before); the plain
 * forms stay for the trap calls inside the runtime's own functions and
 * for a program built by an older compiler (the seed), and print no
 * site. */
static __thread const char *g_trap_loc;

/* The program's trap texts, emitted by the compiler (@__avant_trap_sites);
 * a program without one has none (the weak reference is null). */
extern const char *const __avant_trap_sites[] __attribute__((weak));

static const char *site_text(int32_t site) {
  if (!__avant_trap_sites || site < 0) {
    return NULL;
  }
  return __avant_trap_sites[site];
}

static const char *site_or(int32_t site) {
  const char *t = site_text(site);
  return t ? t : "?";
}

void avant_trap_set_site(int32_t site) {
  g_trap_loc = site_text(site);
}

void avant_trap_clear_site(void) {
  g_trap_loc = NULL;
}

/* The trap's text is formed in a buffer of the thread's own: a trap in a task that may end the task (the recovery
 * point of avant_task.c: a pool worker running a spawned block, not
 * inside a C callback) hands it to avant_task_trapped, which returns to
 * the task's entry and ends the task, and its join gives the text and
 * the site as a TaskError; any other trap prints it as before (the
 * program's stdout flushed first, then "avant runtime: WHAT[ at SITE]",
 * status 1). */
static __thread char g_trap_text[1024];
static int g_trap_exiting;
static __thread size_t g_trap_n;

static void trap_head(void) {
  g_trap_n = 0;
  g_trap_text[0] = 0;
}

__attribute__((format(printf, 1, 2))) static void trap_out(const char *fmt, ...) {
  va_list ap;
  size_t room = sizeof g_trap_text - g_trap_n;
  int k;
  if (room <= 1) {
    return;
  }
  va_start(ap, fmt);
  k = vsnprintf(g_trap_text + g_trap_n, room, fmt, ap);
  va_end(ap);
  if (k > 0) {
    g_trap_n += (size_t)k < room ? (size_t)k : room - 1;
  }
}

/* One exit ends the process: the first thread to end it (a trap that
 * ends the program, `exit(status)` on any thread, the end of main in a
 * program with tasks) goes on; any other that tries meanwhile waits for
 * good, native, so the first one's exit work (stdout's check, the
 * collector's checks at exit, the private directory's removal) neither
 * meets a second exit, which would write the program's output twice and
 * remove the directory twice, nor waits for it at a safepoint (two exits
 * at once hung the program under AVANT_GC_VERIFY=1).
 *
 * The fault handlers call it too (avant_stack.c), so the waiting thread
 * may be in a signal handler, where waiting for a lock is not safe: it
 * stores its state native and wakes a waiting collection only when the
 * handshake's mutex is free (avant_gc_native_begin_signal), never
 * waiting for it; a collection's wait for the other threads reads their
 * states at every tick of its own, so no wake is needed. A thread that
 * faulted holding one of the collector's mutexes keeps it for good, so
 * the first thread's exit-time check (AVANT_GC_VERIFY) waits a bounded
 * time for them and is skipped without them: two faults at once, one
 * inside the collector, hung that exit. */
void avant_exit_claim(void) {
  if (__atomic_exchange_n(&g_trap_exiting, 1, __ATOMIC_ACQ_REL)) {
    avant_gc_native_begin_signal();
    for (;;) {
      pause();
    }
  }
}

/* The constant being computed before main (avant_const_begin): its name
 * and place, as a string object of the program's image; NULL once main
 * runs. A trap meanwhile names it after its own text. */
static const char *g_const_what;

void avant_const_begin(const char *what) {
  g_const_what = what;
}

void avant_const_end(void) {
  g_const_what = NULL;
}

__attribute__((noreturn)) static void trap_tail(void) {
  const char *site = g_trap_loc;
  g_trap_loc = NULL;
  if (avant_task_can_recover()) {
    avant_task_trapped(g_trap_text, site);
  }
  avant_exit_claim();
  fflush(stdout);
  fputs("avant runtime: ", stderr);
  fputs(g_trap_text, stderr);
  if (site) {
    fprintf(stderr, " at %s", site);
  }
  if (g_const_what) {
    size_t n;
    const char *d = avant_str_bytes(g_const_what, &n);
    fprintf(stderr, ", computing %.*s before main", (int)n, d);
  }
  fputc('\n', stderr);
  avant_stack_print_backtrace();
  /* The children the program waits on stop with it, as at a crash or a
   * signal (avant_io.c); the private directory goes at exit. */
  avant_stop_children();
  exit(1);
}

/* A trap whose text a runtime unit formed (avant_str.c's argument
 * checks): the same path. */
void avant_trap_text(const char *what) {
  trap_head();
  trap_out("%s", what);
  trap_tail();
}

/* Integer overflow and division by zero raised by the generated code: fn names
 * the function and the check's line ("Heap.pop (heap.av:14:9)"; the
 * line alone, "Heap.pop (heap.av:14)", when the line has several
 * checks). The checks of one line share one cold block, so LLVM can
 * merge and fold a statement's checks as before. An index out of bounds
 * names the function and where it starts: its checks share one block a
 * function. */
void avant_trap_overflow_in(int32_t fn) {
  trap_head();
  trap_out("integer overflow in %s", site_or(fn));
  trap_tail();
}

void avant_trap_bounds_in(avant_int index, avant_int size, int32_t fn) {
  trap_head();
  trap_out("index %lld out of bounds (size %lld) in %s", (long long)index, (long long)size, site_or(fn));
  trap_tail();
}

void avant_trap_div_zero_in(int32_t fn) {
  trap_head();
  trap_out("division by zero in %s", site_or(fn));
  trap_tail();
}

/* pop on an empty Array (it used to say "index -1 out of bounds"). */
void avant_trap_empty_at(int32_t what, int32_t site) {
  static const char *names[] = {"pop on an empty Array", "shift on an empty Array"};
  g_trap_loc = site_text(site);
  trap_head();
  trap_out("%s", names[what == 1 ? 1 : 0]);
  trap_tail();
}

/* A key added to a Hash, or an element to a Set, during its own walk
 * (h.each, s.each): the walk visits the keys it started with, so the new
 * one would be missed. what: 0 a Hash, 1 a Set; 2 and 3 another key or
 * element deleted; 4 an Array shrunk by its own sort's comparator
 * (compiler/mir/lower_sort.av sort_cmp). */
void avant_trap_walk_at(int32_t what, int32_t site) {
  g_trap_loc = site_text(site);
  trap_head();
  if (what == 1) {
    trap_out("an element was added to a Set during its walk, which would miss it: collect the new elements and add them after the walk");
  } else if (what == 2) {
    trap_out("a key other than the visited one was deleted from a Hash during its walk (or the Hash was cleared), which walks the entries in place: delete the visited key only, collect the keys and delete them after the walk, or use delete_if");
  } else if (what == 3) {
    trap_out("an element other than the visited one was deleted from a Set during its walk (or the Set was cleared), which walks the elements in place: delete the visited element only, collect the elements and delete them after the walk, or use delete_if");
  } else if (what == 4) {
    trap_out("an element was removed from an Array while a sort with a comparator of it ran (a pop or a clear through another name in the comparator), which would leave the sort reading emptied slots: a comparator only compares; sort a copy (sorted) or change the array after the sort");
  } else {
    trap_out("a key was added to a Hash during its walk, which would miss it: collect the new entries and add them after the walk");
  }
  trap_tail();
}

/* A change to an Array a running task reads (avant_rt.h,
 * AVANT_ARRAY_FROZEN): op names the operation
 * (AVANT_FROZEN_*). Generated code tests the freeze itself and calls the
 * _at form, which names the site: an element store, clear, a sort with a
 * block, delete_if, delete_at, shuffle, a fill of other elements, and,
 * in a program that spawns, the call of any runtime mutator. The
 * runtime's own test inside those functions (push's growth, pop, fill,
 * sort, reverse, reserve, insert, concat), which has no site, stays for
 * their other callers. */
static const char *frozen_op(int32_t op) {
  static const char *names[] = {"push", "pop", "clear", "fill", "sort", "reverse", "reserve", "an element store", "delete_if", "insert", "delete_at", "concat", "shuffle"};
  /* 13 is the receiver's store (AVANT_FROZEN_RECV, named by its own
   * text); 14 is try_delete_at, which the compiler passes for itself so
   * that the trap names the method the program called, not the delete_at
   * it is made of. */
  if (op == 14) {
    return "try_delete_at";
  }
  return op >= 0 && op <= 12 ? names[op] : "a change";
}

/* Whether a constant computed before main froze an array or a hash
 * (avant_const_ready, avant_gc_roots.c), and whether any runtime freeze
 * (HTTP handler registration, spawn, or .parallel) occurred outside
 * constant initialization (including on a single-threaded server where
 * g_avant_shared stays 0). */
static int g_const_frozen;
static _Atomic int g_task_frozen;

void avant_trap_note_const_frozen(void) {
  g_const_frozen = 1;
}

__attribute__((visibility("hidden"))) void avant_trap_note_task_frozen(void) {
  atomic_store_explicit(&g_task_frozen, 1, memory_order_relaxed);
}

/* 0: a task's freeze, 1: a constant's, 2: either. */
static int frozen_by(void) {
  if (!g_const_frozen) {
    return 0;
  }
  return (atomic_load(&g_avant_shared) ||
          atomic_load_explicit(&g_task_frozen, memory_order_relaxed)) ? 2 : 1;
}

void avant_trap_frozen(int32_t op) {
  int by = frozen_by();
  trap_head();
  if (by == 1) {
    trap_out("%s on an array a constant holds: a constant's value never changes, at any depth; change a copy (clone())", frozen_op(op));
  } else if (by == 2) {
    trap_out("%s on an array a constant holds or a running task reads: a constant's value never changes, at any depth, and a spawn or .parallel that captured an array keeps it unchanged until the task ends; change a copy (clone()), or join the task before changing the array", frozen_op(op));
  } else {
    trap_out("%s on an array a running task reads: a spawn or .parallel that captured it keeps it unchanged until the task ends, and an HTTP handler from its registration on; join the task, or the task that spawned it, before changing the array", frozen_op(op));
  }
  trap_tail();
}

/* A change to an array while a method call changes one of its elements
 * (avant_array.c, the freeze of a method call): the call's name and
 * site; the trap is told at the call. */
void avant_trap_frozen_call(int32_t op, const char *name, const char *site) {
  g_trap_loc = site;
  trap_head();
  if (op == AVANT_FROZEN_RECV) {
    /* The store is the receiver's, the site the store's. */
    trap_out("a store to the receiver of %s, an element of an array a running task reads: a task started during the call reads the array until it ends; join it before the method changes its receiver", name ? name : "a method");
    trap_tail();
  }
  trap_out("%s on an array while %s, called on one of its elements, runs: the method changes its receiver, so the array's size and order cannot change until it returns; copy the element, call the method on the copy and store it back", frozen_op(op), name ? name : "a method");
  trap_tail();
}

void avant_trap_frozen_at(int32_t op, int32_t site) {
  g_trap_loc = site_text(site);
  avant_trap_frozen(op);
}

/* A reorder of an Array while a walk of it runs (avant_array.c, the
 * walk's mark): the walk's site in the text, the reorder's as the trap's. */
void avant_trap_walk_reorder(int32_t op, const char *walk, const char *site) {
  g_trap_loc = site;
  trap_head();
  trap_out("%s of an array while a walk of it at %s runs: the walk reads the elements by their positions, so it would read some twice and miss others; reorder it before or after the walk, or walk a copy (dup())", frozen_op(op), walk ? walk : "?");
  trap_tail();
}

void avant_trap_frozen_hash(int32_t op) {
  static const char *names[] = {"a store", "delete", "clear"};
  int by = frozen_by();
  trap_head();
  if (by == 1) {
    trap_out("%s on a hash a constant holds: a constant's value never changes, at any depth; change a copy (clone())", op >= 0 && op <= 2 ? names[op] : "a change");
    trap_tail();
  }
  if (by == 2) {
    trap_out("%s on a hash a constant holds or a running task reads: a constant's value never changes, at any depth, and a spawn or .parallel that captured a hash keeps it unchanged until the task ends; change a copy (clone()), or join the task before changing the hash", op >= 0 && op <= 2 ? names[op] : "a change");
    trap_tail();
  }
  trap_out("%s on a hash a running task reads: a spawn or .parallel that captured it keeps it unchanged until the task ends, and an HTTP handler from its registration on; join the task, or the task that spawned it, before changing the hash", op >= 0 && op <= 2 ? names[op] : "a change");
  trap_tail();
}

/* `m.with { }` on a mutex a task held when it trapped: the value may be half-changed, so the block does not run
 * on it. */
void avant_trap_poisoned(void) {
  trap_head();
  trap_out("sync.Mutex.with on a poisoned mutex: a task or an HTTP handler trapped while it held this mutex, so its value may be half-changed");
  trap_tail();
}

void avant_trap_poisoned_at(int32_t site) {
  g_trap_loc = site_text(site);
  avant_trap_poisoned();
}

static __attribute__((noreturn, cold)) void avant_trap_bounds(avant_int index, avant_int size) {
  trap_head();
  trap_out("index %lld out of bounds (size %lld)", (long long)index, (long long)size);
  trap_tail();
}

static __attribute__((noreturn, cold)) void avant_trap_div_zero(void) {
  trap_head();
  trap_out("division by zero");
  trap_tail();
}

void avant_trap_overflow(void) {
  trap_head();
  trap_out("integer overflow");
  trap_tail();
}

/* A shift amount outside 0..width - 1. kind: 16 +
 * 0 Int, 1 Int32, 2 UInt64, 3 UInt32, + 8 for an unsigned amount (the
 * 16 kept an older seed's kinds apart). */
static __attribute__((noreturn, cold)) void avant_trap_shift(int64_t amount, int32_t kind) {
  static const char *names[] = {"Int", "Int32", "UInt64", "UInt32"};
  int t = kind & 3;
  trap_head();
  int top = (t == 1 || t == 3) ? 31 : 63;
  if (kind & 8) {
    trap_out("shift amount %llu out of range for %s (0..%d)", (unsigned long long)amount, names[t], top);
  } else {
    trap_out("shift amount %lld out of range for %s (0..%d)", (long long)amount, names[t], top);
  }
  trap_tail();
}

/* Float64.to_i of NaN, an infinity, or a value outside the Int range.
 * NaN prints as nan whatever its sign bit (the
 * float text prints it so). */
static __attribute__((noreturn, cold)) void avant_trap_to_i(double x) {
  char text[64];
  /* The value as Avant prints it (the shortest round-trip text). */
  avant_fmt_float_text(text, x);
  trap_head();
  trap_out("to_i of Float64 %s out of range for Int", text);
  trap_tail();
}

/* A conversion between integer types whose value the target cannot hold
 * (the correct value or a trap). kind is
 * 16 + from * 4 + to, each 0 Int, 1 Int32, 2 UInt64, 3 UInt32 (the 16
 * kept an older seed's kinds apart). An
 * unsigned value arrives as its bits and prints unsigned. */
static __attribute__((noreturn, cold)) void avant_trap_convert(int64_t value, int32_t kind) {
  static const char *names[] = {"Int", "Int32", "UInt64", "UInt32"};
  static const char *methods[] = {"to_i", "to_i32", "to_u64", "to_u32"};
  int from = (kind >> 2) & 3;
  int to = kind & 3;
  int unsigned_from = from == 2 || from == 3;
  trap_head();
  if (unsigned_from) {
    trap_out("%s of %s %llu out of range for %s", methods[to], names[from], (unsigned long long)value, names[to]);
  } else {
    trap_out("%s of %s %lld out of range for %s", methods[to], names[from], (long long)value, names[to]);
  }
  trap_tail();
}

/* A byte stored outside 0..255: push_byte, a Buf
 * element, chr, repeat_byte. */
void avant_trap_byte(avant_int value) {
  trap_head();
  trap_out("byte %lld out of range (0..255)", (long long)value);
  trap_tail();
}

/* A slice whose bounds are not 0 <= start <= stop <= size (slices trap
 * like indexing). */
void avant_trap_slice(avant_int start, avant_int stop, avant_int size) {
  trap_head();
  trap_out("slice %lld..%lld out of range (size %lld)", (long long)start, (long long)stop, (long long)size);
  trap_tail();
}

/* xs.insert(i, v) at a position outside 0..size. */
void avant_trap_insert(avant_int index, avant_int size) {
  trap_head();
  trap_out("insert at %lld out of range (size %lld)", (long long)index, (long long)size);
  trap_tail();
}

/* A fixed-point precision outside 0..64 (fmt_float and
 * push_fmt_f used to clamp it to 0..16 silently). */
void avant_trap_precision(avant_int prec) {
  trap_head();
  trap_out("precision %lld out of range (0..64)", (long long)prec);
  trap_tail();
}

/* A negative count where a size is meant. what names the
 * operation: 0 Array(T).new's size, 1 repeat_byte's count, 2 repeat's. */
/* A size or capacity past its ceiling (avant_rt.h,
 * AVANT_SIZE_MAX): kind is AVANT_SIZE_STRING, _BUF, _ARRAY or _HASH. */
void avant_trap_size(int32_t kind) {
  static const char *what[] = {"String", "Buf", "Array", "Hash"};
  int k = kind >= 0 && kind <= 3 ? kind : 0;
  trap_head();
  if (k == AVANT_SIZE_HASH) {
    trap_out("Hash would exceed %d slots", AVANT_HASH_SLOTS_MAX);
  } else {
    trap_out("%s would exceed %d %s", what[k], AVANT_SIZE_MAX, k == AVANT_SIZE_ARRAY ? "elements" : "bytes");
  }
  trap_tail();
}

/* An Array of elem_size-byte elements past its ceiling: the 32-bit size
 * (AVANT_SIZE_MAX elements) or, for elements of 4 bytes or more, the
 * storage of one object (at most UINT32_MAX bytes), whichever comes first
 * (avant_array_max). */
void avant_trap_array_size(uint64_t elem_size) {
  uint64_t max = avant_array_max(elem_size);
  trap_head();
  if (max < (uint64_t)AVANT_SIZE_MAX) {
    trap_out("Array would exceed %llu elements of %llu bytes (one object's storage is at most 4294967295 bytes)", (unsigned long long)max, (unsigned long long)elem_size);
  } else {
    trap_out("Array would exceed %d elements", AVANT_SIZE_MAX);
  }
  trap_tail();
}

/* An allocation of more bytes than one object holds (avant_alloc): an
 * Array(T).new(n) whose count is under the 32-bit size but whose elements
 * pass the storage, or C code asking for such an object. The count and
 * element size are not known here, so the bytes are named. */
void avant_trap_object_size(uint64_t nbytes) {
  trap_head();
  trap_out("an object of %llu bytes would exceed one object's storage (at most 4294967295 bytes)", (unsigned long long)nbytes);
  trap_tail();
}

/* Array(T).new(n) past the ceiling, with its site. */
void avant_trap_size_at(int32_t kind, int32_t site) {
  g_trap_loc = site_text(site);
  avant_trap_size(kind);
}

void avant_trap_negative(avant_int n, int32_t what) {
  static const char *names[] = {"Array size", "repeat_byte count", "repeat count", "Buf size", "Hash capacity"};
  trap_head();
  trap_out("%s %lld is negative", names[what >= 0 && what <= 4 ? what : 0], (long long)n);
  trap_tail();
}

/* An Avant value passed to or stored as a C scalar type that cannot hold
 * it (the correct value or a trap).
 * kind is type.av's cs_*: 1 Int8, 2 Int16, 3 UInt8, 4 UInt16, 5 UInt32. */
void avant_trap_c_range(int64_t value, int32_t kind) {
  static const char *names[] = {"?", "Int8", "Int16", "UInt8", "UInt16", "UInt32", "Int32"};
  static const char *ranges[] = {"?", "-128..127", "-32768..32767", "0..255", "0..65535", "0..4294967295", "-2147483648..2147483647"};
  int k = kind >= 1 && kind <= 6 ? kind : 0;
  trap_head();
  trap_out("%lld out of range for the C type %s (%s)", (long long)value, names[k], ranges[k]);
  trap_tail();
}

int64_t avant_checked_add_i64(int64_t a, int64_t b) {
  int64_t r;
  if (__builtin_add_overflow(a, b, &r)) {
    avant_trap_overflow();
  }
  return r;
}

int64_t avant_checked_sub_i64(int64_t a, int64_t b) {
  int64_t r;
  if (__builtin_sub_overflow(a, b, &r)) {
    avant_trap_overflow();
  }
  return r;
}

int64_t avant_checked_mul_i64(int64_t a, int64_t b) {
  int64_t r;
  if (__builtin_mul_overflow(a, b, &r)) {
    avant_trap_overflow();
  }
  return r;
}

uint64_t avant_checked_add_u64(uint64_t a, uint64_t b) {
  uint64_t r;
  if (__builtin_add_overflow(a, b, &r)) {
    avant_trap_overflow();
  }
  return r;
}

uint64_t avant_checked_sub_u64(uint64_t a, uint64_t b) {
  uint64_t r;
  if (__builtin_sub_overflow(a, b, &r)) {
    avant_trap_overflow();
  }
  return r;
}

uint64_t avant_checked_mul_u64(uint64_t a, uint64_t b) {
  uint64_t r;
  if (__builtin_mul_overflow(a, b, &r)) {
    avant_trap_overflow();
  }
  return r;
}

int64_t avant_checked_div_i64(int64_t a, int64_t b) {
  if (b == 0) {
    avant_trap_div_zero();
  }
  if (a == INT64_MIN && b == -1) {
    avant_trap_overflow();
  }
  return a / b;
}

int64_t avant_checked_rem_i64(int64_t a, int64_t b) {
  if (b == 0) {
    avant_trap_div_zero();
  }
  if (a == INT64_MIN && b == -1) {
    return 0;
  }
  return a % b;
}

uint64_t avant_checked_div_u64(uint64_t a, uint64_t b) {
  if (b == 0) {
    avant_trap_div_zero();
  }
  return a / b;
}

uint64_t avant_checked_rem_u64(uint64_t a, uint64_t b) {
  if (b == 0) {
    avant_trap_div_zero();
  }
  return a % b;
}

/* The CPU check. The compiler records in every
 * program the x86-64 level its code needs (`__avant_cpu_level`: 1 x86-64,
 * 2-4 x86-64-v2 to v4; 0x100 set for --cpu=native, with the compiling
 * machine's level). Before main, a CPU without that level stops the
 * program with a message naming the flag to rebuild with, instead of an
 * illegal-instruction crash somewhere later. This file is compiled for
 * plain x86-64, so the check itself runs anywhere. A program built by a
 * compiler older than the record has none (the weak reference is null). */
extern const int32_t __avant_cpu_level __attribute__((weak));

static int cpu_host_level(void) {
  __builtin_cpu_init();
  if (__builtin_cpu_supports("x86-64-v4")) {
    return 4;
  }
  if (__builtin_cpu_supports("x86-64-v3")) {
    return 3;
  }
  if (__builtin_cpu_supports("x86-64-v2")) {
    return 2;
  }
  return 1;
}

static const char *cpu_level_name(int level) {
  static const char *names[] = {"x86-64", "x86-64", "x86-64-v2", "x86-64-v3", "x86-64-v4"};
  return names[level >= 1 && level <= 4 ? level : 1];
}

__attribute__((constructor)) static void avant_cpu_check(void) {
  int need;
  int have;
  const int32_t *rec = &__avant_cpu_level;
  if (!rec) {
    return;
  }
  need = *rec & 0xff;
  have = cpu_host_level();
  if (need <= have) {
    return;
  }
  {
    static const char *flags[] = {"baseline", "baseline", "v2", "v3", "v4"};
    if (*rec & 0x100) {
      fprintf(stderr,
              "avant runtime: this program was built with --cpu=native on an %s machine, and this CPU has only %s: "
              "rebuild it with --cpu=%s (or on this machine)\n",
              cpu_level_name(need), cpu_level_name(have), flags[have]);
    } else {
      fprintf(stderr,
              "avant runtime: this program was built for %s (--cpu=%s), and this CPU has only %s: rebuild it with "
              "--cpu=%s\n",
              cpu_level_name(need), flags[need], cpu_level_name(have), flags[have]);
    }
  }
  exit(1);
}

/* main's (or run's) Int result outside 0..255:
 * the OS keeps only its low byte, so 256 failures would read as success. */
void avant_trap_exit_status_at(avant_int status, int32_t site) {
  g_trap_loc = site_text(site);
  trap_head();
  trap_out("exit status %lld out of range (0..255)", (long long)status);
  trap_tail();
}

/* A C function declared `: String` that returned NULL; `String?` reads NULL as
 * nil. */
void avant_trap_c_null_at(const char *name, int32_t site) {
  g_trap_loc = site_text(site);
  trap_head();
  trap_out("C function %s returned NULL for String (declare String?)", name);
  trap_tail();
}

/* An enum value that is no member: a value a C
 * function gave for an enum, or one reaching a switch that names every
 * member. name is the enum's. */
void avant_trap_enum_at(int64_t value, const char *name, int32_t site) {
  g_trap_loc = site_text(site);
  trap_head();
  trap_out("%lld is not a member of %s", (long long)value, name);
  trap_tail();
}

/* A constant computed before main whose value is a failure (nil, an
 * error): what names it. */
void avant_trap_const_at(const char *what, int32_t site) {
  g_trap_loc = site_text(site);
  trap_head();
  {
    size_t n;
    const char *d = avant_str_bytes(what, &n);
    trap_out("%.*s", (int)n, d);
  }
  g_const_what = NULL;
  trap_tail();
}

/* `x.expect(why)` on an optional that holds nil: the program's own text. */
void avant_trap_expect_at(const char *why, int32_t site) {
  g_trap_loc = site_text(site);
  trap_head();
  {
    /* The program's text: its bytes by length (a view has no
     * terminator of its own). */
    size_t n;
    const char *d = avant_str_bytes(why, &n);
    trap_out("%.*s", (int)n, d);
  }
  trap_tail();
}

/* The sited forms of the traps above that the generated code raises: the site,
 * then the trap. */
void avant_trap_bounds_at(avant_int index, avant_int size, int32_t site) {
  g_trap_loc = site_text(site);
  avant_trap_bounds(index, size);
}

void avant_trap_div_zero_at(int32_t site) {
  g_trap_loc = site_text(site);
  avant_trap_div_zero();
}

void avant_trap_overflow_at(int32_t site) {
  g_trap_loc = site_text(site);
  avant_trap_overflow();
}

void avant_trap_shift_at(int64_t amount, int32_t kind, int32_t site) {
  g_trap_loc = site_text(site);
  avant_trap_shift(amount, kind);
}

void avant_trap_to_i_at(double x, int32_t site) {
  g_trap_loc = site_text(site);
  avant_trap_to_i(x);
}

void avant_trap_c_range_at(int64_t value, int32_t kind, int32_t site) {
  g_trap_loc = site_text(site);
  avant_trap_c_range(value, kind);
}

void avant_trap_convert_at(int64_t value, int32_t kind, int32_t site) {
  g_trap_loc = site_text(site);
  avant_trap_convert(value, kind);
}

void avant_trap_byte_at(avant_int value, int32_t site) {
  g_trap_loc = site_text(site);
  avant_trap_byte(value);
}

void avant_trap_negative_at(avant_int n, int32_t what, int32_t site) {
  g_trap_loc = site_text(site);
  avant_trap_negative(n, what);
}
