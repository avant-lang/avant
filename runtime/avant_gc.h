#ifndef AVANT_GC_H
#define AVANT_GC_H

#include "avant_rt.h"

#include <pthread.h>
#include <stdatomic.h>
#include <time.h>

/*
 * The collector's interface to the rest of the runtime.
 *
 * The collector lives in runtime/avant_gc_*.c (avant_gc_internal.h lists
 * the files and is private to them). A runtime unit outside the
 * collector (strings, arrays, hashes, Buf, JSON, HTTP, I/O, tasks,
 * codecs) includes this header and calls only what it declares. Every
 * function here but the runtime-internal entries is also
 * declared, identically, by the shipped avant_rt.h, which generated
 * code uses; the declarations are repeated so this file states the
 * collector's surface on its own, and a mismatch with avant_rt.h is a
 * compile error. g_avant_shared, the no-GC region (avant_gc_nogc_begin/end) and the
 * handle scopes (AvantGcFrame's fields, AVANT_GC_SCOPE) are the
 * names here avant_rt.h does not ship (it declares avant_gc_top and the
 * frame entries generated code uses).
 *
 * What the collector does at these calls, as the callers rely on it
 * today (a description of the current behavior, not a new contract):
 *   - avant_alloc may collect. A young collection (S+)
 *     promotes young objects in place and copies the survivors of the
 *     young blocks it evacuates, rewriting root slots, runtime TLS slots
 *     and the fields of the objects it scanned; it never reads or
 *     rewrites a word of the C stack (the conservative scans are retired:
 *     runtime C roots what it holds, RC1 below), and pinned objects
 *     never move. A full collection
 *     may evacuate sparse mature blocks holding no pinned object; it
 *     rewrites every precise reference. Every other registered thread is
 *     stopped at a safepoint or native meanwhile (the safepoint
 *     handshake, avant_gc_safepoint.c; before it, another thread's C
 *     code could run while a collection moved what it held).
 *   - avant_gc_defer_enter/leave (avant_gc_nogc_begin/end) bracket a
 *     region in which no collection runs (regions nest); the entry
 *     collects nothing (RC4 below).
 *   - A store of a reference into a heap object is preceded by
 *     avant_barrier on that object, or by
 *     avant_barrier_slot(object, slot) when the slot is known: a mature large
 *     buffer of references (a pointer buffer or an element buffer of
 *     structs holding references: a carded object) is then
 *     scanned at a young collection only in the 256-byte cards a store
 *     marked; avant_barrier on such a buffer counts every card.
 *   - avant_pin/avant_unpin keep an object at its address while C holds
 *     it (counted). avant_pin_field/avant_release_range are the pins of
 *     C-layout field stores, recorded by the field's address until a
 *     `release` (avant_rt.h).
 *     avant_alloc_in_mature(1) makes the calling thread
 *     allocate in the mature space, which a young collection never
 *     moves, until avant_alloc_in_mature(0) (no runtime unit uses it:
 *     the pool's workers, the HTTP loop threads and
 *     foreign threads allocate young in their own young blocks).
 *   - A thread that runs Avant code registers itself
 *     (avant_gc_register_thread) before its first allocation and
 *     unregisters when no Avant frame of it is active; a thread with no
 *     Avant caller opens a base frame with avant_gc_enter/avant_gc_leave
 *     (the HTTP loop threads). A thread that exits still registered (a
 *     foreign C thread, registered by its first avant_gc_enter) is
 *     unregistered by its exit (a pthread key destructor).
 *   - g_avant_shared is 0 until a second thread registers and 1 from
 *     then on: while it is 0, the one mutator may skip the world lock
 *     (avant_array.c, avant_str.c).
 *   - avant_gc_heap_goal_collect may run a full collection; it is called
 *     only where the caller's C frames hold no references (the HTTP
 *     dispatch).
 *   - A runtime unit that keeps a heap reference in a thread-local
 *     variable registers that slot once per thread with
 *     avant_gc_add_root before it first holds one (avant_hash.c's last
 *     key); the collections on that thread read and rewrite it like a
 *     root slot (it replaced a callback from the collector into
 *     avant_hash.c).
 *
 * The runtime-C contract, RC1-RC5 (it replaces the earlier defer
 * discipline and named safepoints). A runtime C function is a mutator
 * like generated code:
 * any call that may collect (an allocation, a helper that allocates, a
 * callback into Avant) may run a young collection that moves the young
 * objects it can (S+'s copy) and frees the unreached ones, or a full
 * collection that may evacuate mature blocks. The caller of a runtime
 * entry has rooted its own references (compiler/mir/gc.av); what the
 * function holds in C across such a call is its own business:
 *
 *   RC1. Handles. A heap reference held across a call that may collect
 *   is kept in a C local registered in a handle scope, and read from
 *   that local after the call:
 *       AVANT_GC_SCOPE(2);        a frame of 2 slots on avant_gc_top
 *       AVANT_GC_ROOT(0, &a);     slot 0 names the local a
 *       AVANT_GC_ROOT(1, &b);
 *       p = avant_alloc(...);     may collect, may move a and b
 *       memcpy(p, a, na);         a, b re-read from their locals
 *       AVANT_GC_UNSCOPE();       optional: the scope also ends with
 *                                 the C block that declared it
 *   The scope is a frame of the thread's chain (generated code's frames,
 *   the same slots, so the collector gains no root kind): a young
 *   collection relocates each slot (an interior address keeps its
 *   offset; a value that is no heap address is left alone), a
 *   defragmenting full collection rewrites it. Slots are registered in order (0, 1, ...), before the
 *   first call that may collect; at most one scope per C block (open a
 *   nested block for a second). It is thread-local, takes no lock and
 *   allocates nothing. The same in a shared program: other threads
 *   collect only while this one is stopped at a
 *   safepoint or native (the handshake), so a scope no longer
 *   holds a no-GC region there (before the safepoint handshake it did,
 *   and took the world lock twice).
 *
 *   RC2. No raw derived pointer across a collecting call. An interior
 *   pointer (s + start) or a buffer's data pointer (h->keys, a->buf,
 *   b->data) is recomputed from its handle after every call that may
 *   collect; a function that needs one across such a call roots the
 *   derived pointer itself (a slot may hold an interior address). Fresh
 *   objects the function allocated and has not published yet are
 *   handles too (hash grow's new buffers; split's array being filled).
 *
 *   RC3. Barriers. Every store of a reference into a heap object
 *   has avant_barrier on that object (or avant_barrier_at on the
 *   stored-to address, or avant_barrier_slot with the slot) before the
 *   store (RC5; it used to be allowed after the store) and so before
 *   the next call that may collect (a hash insert by a slice and
 *   array_grow lost young keys and elements without one). A store into
 *   an element buffer that knows its slot uses avant_barrier_slot (card
 *   marking); a bulk copy or fill barriers the buffer
 *   with avant_barrier, which counts every card.
 *
 *   RC5. The barrier first. A store that
 *     changes a reference word of an object the function did not
 *     allocate in the same call comes after the barrier on that object
 *     (avant_barrier, avant_barrier_slot: RC3's call, before the store
 *     and not after it), and a function that only removes references or
 *     moves them among the object's words (a clear, a delete that shifts,
 *     a sort, a reverse) calls avant_gc_overwrite on it first; one that
 *     moves them with no barrier per moved slot (a sort, a reverse) also
 *     calls avant_gc_moved, so that a carded buffer's cards still cover
 *     its young references. The
 *     barrier's slow call logs what the object held at the last full
 *     collection, which is what lets a complete collection prove the old
 *     heap unchanged (avant_gc_proof.c); a store before it loses the
 *     reference it overwrote from the log. AVANT_GC_VERIFY=1 stops the
 *     program at the late barrier ("a store came before its barrier") or
 *     at the next full collection ("a reference was overwritten with no
 *     barrier before the store").
 *
 *   RC4. No-GC regions, only where C cannot root. Where references live
 *   inside a C library's own data structures while it calls back or
 *   allocates (none in the runtime since the safepoint handshake
 *   retired the HTTP/WS sends' regions; see the checklist), the
 *   function brackets the region with avant_gc_nogc_begin/end (regions
 *   nest; one process-wide depth, under the world lock). Allocation
 *   inside is allowed and counted against the young budget and the heap
 *   limit (past the limit the full collection runs after the
 *   region, unless the region alone exceeds it); the policy's
 *   collection request is not lost: the budget stays spent, so the
 *   first collection point after the region runs it. A collection
 *   requested explicitly inside (avant_gc_collect) is deferred to that
 *   point too, and under AVANT_GC_VERIFY=1 any collection attempted
 *   inside dies naming the region's function ("collection inside a
 *   no-GC region (...)"). avant_gc_defer_enter/leave, the ABI names
 *   user --cc C may call, are the same region; generated code never
 *   emits either.
 *
 *   A function that allocates but holds no reference across the
 *   allocation (its inputs are C memory, or it reads nothing after it)
 *   needs no scope; tools/gc-lint.sh asks such a function for a comment
 *   "gc-lint: holds nothing" naming why.
 *
 *   How it is checked: AVANT_GC_STRESS=1 runs
 *   a young collection before every allocation (avant_alloc; generated
 *   code's allocations too, the inline path being
 *   off under it) that moves
 *   every young object S+ can move and fills freed memory with 0xdb
 *   (the stress mode, avant_gc_collect.c). An object is young only
 *   through two collections (an aged copy at the first, the promoting
 *   copy at the second), so a function that breaks RC1 or RC2 reads
 *   poison or an old copy at once only when the object it keeps was made
 *   by one of the last two allocations; AVANT_GC_STRESS_AGE=N keeps every
 *   object young, moved at each collection, through its first N
 *   collections, so an argument made by any of the last N allocations
 *   meets the move (the young-keeping variant). The stress mode also
 *   collects once in the world lock's wait of avant_gc_large_trim, a
 *   call that does not collect itself but whose wait lets another thread
 *   collect: one thread never waits there, so a handle that matters
 *   only then (the Buf of avant_buf_take_str, the parse's pool) is
 *   checked too; AVANT_GC_VERIFY=1's
 *   remembered-set check catches RC3; tools/gc-lint.sh fails the gate
 *   when an allocating call stands in a function with neither a scope,
 *   a region nor the comment.
 *
 *   The checklist (every allocation site of runtime C outside the
 *   collector and what it holds across the allocation, every
 *   row converted; "C" converted to RC1-RC3, "N" nothing
 *   held, or a no-GC region kept, with its reason):
 *     row (unit)                                   verdict
 *     avant_str_concat, _cat_int, _from_int_bytes  C (operands, array)
 *     dup_bytes_at, slice, strip (avant_str.c)     C (text + offset, RC2)
 *     avant_str_split, _fields, chars_build        C (array filled in
 *                                                  place, str_array_new)
 *     avant_str_repeat_byte, avant_hash_create     N (integer inputs)
 *     array push_slot/_ptr/_i32, reserve,
 *       array_grow                                 C (scope on growth)
 *     avant_array_copy                             C
 *     buf_append_slow, buf_grow                    C
 *     avant_buf_new, _to_str, _ensure,
 *       avant_bytes_to_buf                         C
 *     hash grow, setters, inserts by a slice       C
 *     put, upsert (their growth)                   C
 *     keys/vals (hash_collect; was items[])        C (array first, RC2)
 *     avant_json_parse                             C (yyjson allocates
 *                                                  from its own pool)
 *     copy_str (avant_json.c)                      C
 *     base64 encode/decode, zlib                   C
 *     avant_argv, avant_sys_list                   C (array filled in
 *                                                  place)
 *     io dup_bytes, avant_llvm.c avant_string      N (C memory)
 *     avant_spawn_h (avant_task.c)                 C (the record is a
 *                                                  task root, added
 *                                                  before the first
 *                                                  collecting call, read
 *                                                  from the root)
 *     avant_join, fs_copy (a native wait)          C (scope)
 *     HTTP make_string/_bytes, packed headers      C
 *     HTTP/WS send, close, respond                 N (no safepoint
 *                                                  inside: no thread
 *                                                  collects meanwhile;
 *                                                  their regions went
 *                                                  with the handshake)
 *     HTTP client fetch                            the request pinned
 *                                                  for its native loop
 *     HTTP server state in srv (C memory) across
 *       dispatch                                   pinned for the serve
 *                                                  (with one loop
 *                                                  the program may stay
 *                                                  unshared and S+
 *                                                  could move it)
 *     g_last_key (avant_hash.c), g_json_pool
 *       (avant_json.c)                             runtime roots
 *                                                  (avant_gc_add_root)
 *
 *   One young budget: avant_nursery_held
 *   counts every young byte, the nursery's and the young large
 *   objects', helper allocations included; a collection is due when it
 *   reaches avant_young_bytes.
 *
 *
 *   The young collection's two-way rule, R1'. A young collection
 *   scans one level of every
 *   non-young object that is named (a) by a root (a frame slot, a pin, a
 *   runtime root of avant_gc_add_root), or (b) by a field of a young
 *   object; deeper non-young
 *   objects are followed only when they are remembered themselves. The
 *   generated code's fresh-store exemption relies on it (a buffer
 *   promoted in the middle of its fill is still found through its
 *   slot), and so did the runtime builders that fill a
 *   born-mature large reference buffer (array_grow, str_array_build,
 *   hash_array_str, avant_array_copy, avant_argv: a young array header
 *   (b) or a root (a) names the buffer), which also barrier the
 *   buffer (every large
 *   object is born young, except a mature-allocating thread's, and an
 *   edge to a young large object is remembered like any young edge).
 *   AVANT_GC_VERIFY checks the generational invariant in this wording
 *   before every young collection: every young reference held by a
 *   non-young object's field is held by a remembered object or by an
 *   object R1' names this cycle ("missing barrier: ..." otherwise).
 */

/*
 * The collector's settings: the environment variables below, read once
 * when the collector starts (gc_init_slow, avant_gc_collect.c) into one
 * settings struct. One rule for all of them: unset or empty is the
 * default; a switch is
 * on for exactly 1 and off for exactly 0; a number is decimal digits
 * only, in its range; any other value is reported on stderr at start-up
 * ("avant runtime: warning: ...") and the default applies.
 *
 *   AVANT_YOUNG_MB         number, 0..2^30, default 0: the young
 *                          generation's budget in MiB, fixed; 0 is the
 *                          adaptive budget (4 MiB to start, within 4 to
 *                          32 MiB)
 *   AVANT_HEAP_MAX_MB      number, 0..2^30, default 0: the heap limit in
 *                          MiB ("heap limit" past it, a stop with status
 *                          1); 0 is no limit
 *   AVANT_HEAP_RESERVE_GB  number, 1..2^20, default 64 (under an
 *                          address-space limit, a quarter of it): the
 *                          heap's address reservation in GiB, halved on
 *                          refusal down to 256 MiB; refused there, a trap
 *                          (status 1) before main; a heap that fills it,
 *                          a trap too ("heap reservation exhausted")
 *   AVANT_NURSERY          switch, default 1: the young generation; 0
 *                          is full, non-moving collections only
 *   AVANT_GC_DEFRAG        switch, default 1: mature evacuation in full
 *                          collections
 *   AVANT_GC_PROOF         switch, default 1: a complete collection
 *                          (avant_gc_collect, std.gc's gc.collect())
 *                          runs as a young collection when the collector
 *                          can prove that no old object died since the
 *                          last full collection (avant_gc_proof.c); 0:
 *                          it always traces
 *   AVANT_GC_VERIFY        switch, default 0: the collector's checkers
 *                          (avant_gc_verify.c)
 *   AVANT_GC_STATS         switch, default 0: one statistics line on
 *                          stderr at exit
 *   AVANT_GC_STRESS        switch, default 0: the full stress mode
 *                          (testing):
 *                          a young collection before every allocation
 *                          (outside no-GC regions): runtime C's, and
 *                          generated code's and
 *                          user C's, the inline allocation path being
 *                          never published under it; every
 *                          young collection evacuates
 *                          every young block nothing names imprecisely
 *                          (mixed blocks too), and freed memory (free
 *                          young lines, evacuated blocks, freed large
 *                          runs) is filled with 0xdb
 *   AVANT_GC_STRESS_AGE    number, 2 to 255, default 2, read only under
 *                          AVANT_GC_STRESS=1 (testing): the young
 *                          collections an object lives through before
 *                          the stress mode promotes it; each one before
 *                          the last copies it, still young, so it moves
 *                          at every one of its first N collections (2:
 *                          the stress mode's own aging, one aged copy)
 *
 * Retired (setting one is reported and has no effect):
 * AVANT_NURSERY_DISCARD, AVANT_GC_REM_FRONTIER, AVANT_GC_YOUNG_SIZING,
 * AVANT_GC_COPY_RESERVE; and AVANT_GC_STACK_REWRITE (with
 * the conservative C-stack scans; it had had no effect for some time). Removed
 * earlier: AVANT_NURSERY_STACK,
 * AVANT_NURSERY_STACKMAP.
 */

void *avant_alloc(uint64_t nbytes, uint32_t type_id);
void avant_alloc_in_mature(int32_t on);
void avant_barrier(void *obj);
void avant_barrier_slot(void *obj, void *slot);
void avant_gc_defer_enter(void);
void avant_gc_defer_leave(void);
/* Runtime-internal: avant_gc_nogc_begin/end
 * (below) are entries of avant_rt.o that only the runtime's other
 * objects call. avant_rt.h does not
 * declare them, and their visibility is hidden: no linked image exports
 * them (the second section of avant_rt.exports). avant_gc_quiet_defer_enter
 * went with the regions it opened. */
void avant_pin(void *payload);
void avant_unpin(void *payload);
int avant_is_heap(void *payload);
void avant_world_lock(void);
void avant_world_unlock(void);
void avant_gc_register_thread(void);
void avant_gc_unregister_thread(void);
void avant_gc_enter(void);
void avant_gc_leave(void);
void avant_gc_heap_goal_collect(void);
void avant_gc_add_root(void **slot);
extern atomic_int avant_gc_requested;
void avant_gc_poll(void);
/* A native region (avant_rt.h has the rule): between these the thread
 * touches no heap object it has not pinned and no slot of its own frame
 * records or handle scopes, which another thread's collection reads and
 * writes back meanwhile. */
void avant_gc_native_begin(void);
void avant_gc_native_end(void);
/* Runtime-internal: a blocking lock or condition wait at
 * a collecting call (the handshake's rule 2 in avant_gc_safepoint.c: a
 * thread blocked in a runtime wait is native): an uncontended
 * lock is taken at once; a contended one, and every wait, is native, so
 * a collection does not wait for this thread, and the thread returns to
 * running only when no collection is in progress (the mutex is held
 * again on return). A collection may run meanwhile: the caller holds
 * every heap reference it needs after the call in a handle scope (RC1)
 * and reads no heap object while waiting. A wait inside a no-GC region
 * stays running. timedwait returns pthread_cond_timedwait's result. */
__attribute__((visibility("hidden"))) void avant_gc_lock(pthread_mutex_t *m);
/* Runtime-internal: the lock of the process's environment
 * (avant_io.c). Every runtime setenv and unsetenv holds it, and so does
 * the copy of the environment a child with changes of its own is given
 * (made before the fork: the child never changes its environment, whose
 * C library lock another thread may have held at the fork). Taken with
 * avant_gc_lock. */
__attribute__((visibility("hidden"))) extern pthread_mutex_t avant_env_mu;
__attribute__((visibility("hidden"))) void avant_gc_cond_wait(pthread_cond_t *cv, pthread_mutex_t *m);
__attribute__((visibility("hidden"))) int avant_gc_cond_timedwait(pthread_cond_t *cv, pthread_mutex_t *m,
                                                                 const struct timespec *deadline);
extern atomic_int g_avant_shared;

/* RC4's no-GC regions (the contract above). Hidden: only
 * the runtime's other objects call them; user --cc C has the ABI names
 * avant_gc_defer_enter/leave, which open and close the same region. */
__attribute__((visibility("hidden"))) void avant_gc_nogc_begin(void);
__attribute__((visibility("hidden"))) void avant_gc_nogc_end(void);
/* The calling thread's region depth, and the depth set back to one read
 * before (the task runtime's recovery point: a trap inside a region C
 * opened skips its leave). Hidden. */
__attribute__((visibility("hidden"))) int avant_gc_nogc_depth(void);
/* avant_gc_native_begin from a fault handler: the state stored, a waiting
 * collection woken only when the handshake's mutex is free; never waits
 * (the exit claim's loser, avant_rt_traps.c). Hidden. */
__attribute__((visibility("hidden"))) void avant_gc_native_begin_signal(void);
__attribute__((visibility("hidden"))) void avant_gc_nogc_restore(int depth);
__attribute__((visibility("hidden"))) int avant_gc_hold_depth(void);
__attribute__((visibility("hidden"))) void avant_gc_hold_restore(int depth);
/* A helper about to replace a young large object it allocated before
 * (avant_json_parse's pool) runs the due young collection first when the
 * new one alone fills the young budget (avant_gc_alloc.c).
 * It may collect. Hidden. */
__attribute__((visibility("hidden"))) void avant_gc_young_before(uint64_t bytes);
/* A heap object's payload made NBYTES long in place (never longer than it
 * is): the one way a block object's size may change after its allocation
 * (the collector walks the headers of a hole end
 * to end for the late start bits, avant_gc_alloc.c, and the bytes freed
 * are left as a filler header that the walk passes over). For a string
 * allocated with slack and shortened before anything else sees it
 * (avant_zlib.c). A large object's size is set and its pages kept
 * (avant_gc_large_trim gives pages back). Never collects. */
__attribute__((visibility("hidden"))) void avant_gc_shrink(void *payload, uint64_t nbytes);
__attribute__((visibility("hidden"))) void *avant_alloc_bytes_unzeroed(uint64_t nbytes);
/* The smallest Bytes the collector allocates as a large object (its
 * SCALAR_LOS_MIN): one that avant_alloc_unzeroed may leave unzeroed. */
#define AVANT_GC_BYTES_LARGE 6144
/* Room for NBYTES of Bytes that the caller writes before anything reads
 * it (a Buf's storage past its size, a buffer of scalars past its size):
 * avant_alloc_unzeroed for a large one, avant_alloc for a block one,
 * the size test inline so a small allocation pays no extra call. */
static inline void *avant_alloc_bytes_room(uint64_t nbytes) {
  return nbytes >= AVANT_GC_BYTES_LARGE ? avant_alloc_unzeroed(nbytes, 0) : avant_alloc(nbytes, 0);
}
/* A helper that owns a large Bytes object keeps only its first NEW_SIZE
 * bytes; the run's pages past them go back now (avant_gc_los.c). 1 when
 * trimmed, 0 when PAYLOAD is not a large unpinned
 * Bytes object, NEW_SIZE is larger than its size or under the size a
 * large Bytes object starts at (6 KiB). Not a collecting call.
 * Hidden. */
__attribute__((visibility("hidden"))) int avant_gc_large_trim(void *payload, uint64_t new_size);
/* A large young object PAYLOAD, which the caller alone names, grown in
 * place to NEW_SIZE bytes when the pages after it are free (the added
 * bytes zeroed unless NOZERO); 1 when it was, 0 otherwise (nothing
 * changed). Takes the world lock; not a collecting call. Hidden. */
__attribute__((visibility("hidden"))) int avant_gc_large_extend(void *payload, uint64_t new_size, int nozero);
/* A growth replaced the large buffer PAYLOAD and no longer names it: it is
 * freed now unless a root of this thread names it, it is pinned, mature
 * with reference fields, or the program is shared (avant_gc_los.c). 1 when
 * freed. Under AVANT_GC_VERIFY=1 the freed run
 * stays PROT_NONE until the next collection begins, and an access is
 * reported as DROP names it (1: a Buf's storage, whose C pointer came from
 * avant_buf_bytes; 2: another runtime buffer). Not a
 * collecting call. Hidden. */
__attribute__((visibility("hidden"))) int avant_gc_large_drop(void *payload, int drop);

/* avant_barrier_slot with its first test in line: a store into SLOT of
 * OBJ, a heap object's start (not null), needs nothing while OBJ is young
 * (a young object is scanned whole), which is the usual state of a buffer
 * being filled, nor while it is in the remembered set (its REM bit, 0x10:
 * the set's next young collection scans it whole), the two bits the
 * generated code's inline test reads too; one test of both costs what
 * the test of YOUNG alone did (the bits are a heap object's only: a
 * static object makes the call, which returns). Only a mature object not
 * yet remembered or a carded one (its REMC bit is not REM: each store
 * marks its card) makes the call. For the runtime's element stores,
 * which make the barrier call before the store (RC5): with the call
 * skipped the store's operands need not be kept across it. An element
 * store into a remembered small buffer took two calls a store
 * (avant_barrier_slot, then avant_barrier to find the bit): a binary
 * heap's sift through avant_array_set_ptr spent 15% of its time there. */
/* A header's flag bits as a mutator reads them in a shared program:
 * a relaxed atomic load (on x86-64 the same 16-bit load as a plain
 * read). Other threads change a mutator-visible header's bits only by
 * atomic read-modify-writes (the barrier's REM, REMC and CARD_ALL, a
 * pin's PINNED: gc_hdr_or and gc_hdr_and), so a plain read of the same
 * 16 bits beside them is a data race by C's rules even though the value
 * it may read is one of the values written. What a stale value may do:
 * the barriers read REM or REMC clear when another thread has just set
 * it, and make their call, which tests the bit again atomically and
 * returns; they read one set, and skip a call whose effect another
 * thread's barrier has already made (the object is in that thread's
 * buffer, merged at the next collection's pause). The bits a mutator
 * reads for a decision of its own (HEAP, YOUNG, LARGE, the type's) are
 * set at the object's birth or by a collection, both ordered before any
 * other thread holds the object, and no other thread changes them while
 * the program runs. In a collection every other thread is stopped, and
 * the collector reads the bits plainly. */
static inline uint16_t avant_hdr_flags(const AvantHeader *h) {
  return __atomic_load_n(&h->flags, __ATOMIC_RELAXED);
}

/* Whether any bit of MASK (of the flags' low byte) is set in H's flags:
 * the relaxed load above and its test, written on x86-64 as the one test
 * of memory a plain read compiled to (clang folds no atomic load into a
 * test: the `movzwl` and `test` cost the runtime's element stores, whose
 * barrier test this is, one instruction each). An aligned byte load is
 * single-copy atomic on x86-64, and an assembly operand is no access of
 * C's, so this is no data race either. Under ThreadSanitizer it is the
 * atomic load itself, which the tool sees. */
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define AVANT_HDR_TEST_ATOMIC 1
#endif
#endif
#if defined(__SANITIZE_THREAD__) || !defined(__x86_64__)
#define AVANT_HDR_TEST_ATOMIC 1
#endif
static inline int avant_hdr_low_any(const AvantHeader *h, uint8_t mask) {
#ifdef AVANT_HDR_TEST_ATOMIC
  return (avant_hdr_flags(h) & mask) != 0;
#else
  int r;
  __asm__("testb %2, %1" : "=@ccnz"(r) : "m"(*(const uint8_t *)&h->flags), "i"(mask));
  return r;
#endif
}

static inline void avant_barrier_slot_young(void *obj, void *slot) {
  if (!avant_hdr_low_any(avant_header(obj), 0x30u)) {
    avant_barrier_slot(obj, slot);
  }
}

/* RC5: references among OBJ's words are about to be removed or moved
 * (nothing is stored that OBJ does not hold). Never collects. The call
 * is made only for an object that is not young while the collector logs
 * stores (avant_gc_proof_logging: one byte, set from a full collection's
 * end while the proof that the old heap is unchanged may still hold, and
 * under AVANT_GC_VERIFY=1), so before a program's first full collection,
 * and after the log broke (a store into a large holder, a full log), it
 * costs a load and a test. The byte is ABI: generated code reads it in
 * its inline pop of a reference (compiler/llvm/emit_gc.av ll_array_pop),
 * which clears the popped word itself and takes the runtime's call only
 * when this call would do something. */
extern uint8_t avant_gc_proof_logging;
__attribute__((visibility("hidden"))) void avant_gc_overwrite_slow(void *obj);
static inline void avant_gc_overwrite(void *obj) {
  if (__builtin_expect(avant_gc_proof_logging, 0) && obj &&
      (avant_header(obj)->flags & (AVANT_FLAG_HEAP | AVANT_FLAG_YOUNG)) == AVANT_FLAG_HEAP) {
    /* A plain read: the byte is set only while one thread runs (a
     * second thread breaks the proof and clears it before it runs, under
     * the handshake), so no other thread changes the flags meanwhile. */
    avant_gc_overwrite_slow(obj);
  }
}
/* References are about to move among OBJ's words (a reverse, a sort: the
 * same references, other places). A carded buffer remembered by its
 * cards (REMC) then counts every card until the next young collection,
 * which scans it whole and marks its cards again: a young reference in a
 * marked card may land in a clear one, which that collection would not
 * read. One not in the set names no young object, and needs nothing.
 * Every other object is remembered whole or young, which a move within
 * it keeps true. Never collects. Hidden. */
__attribute__((visibility("hidden"))) void avant_gc_moved(void *obj);
/* AVANT_GC_VERIFY=1's own pages for a Buf's storage (avant_gc_alloc.c):
 * NBYTES of scalar storage on its own page run
 * (a large Bytes object at any size), so that a growth that replaces it
 * can protect it whole, or NULL. Only under the verifier in a program
 * that is not shared, and only for OLD (the Buf's storage now): with MOVE
 * 0, when OLD is on its own pages (a growth keeps them); with MOVE 1, when
 * OLD is in a block, not pinned, and no root of this thread names it
 * (avant_buf_bytes moves it before C sees it). Never collects (no
 * safepoint, no policy: the due collection waits for the next
 * allocation); NULL too when the heap limit would need one. Hidden. */
__attribute__((visibility("hidden"))) void *avant_gc_verify_paged(void *old, uint64_t nbytes, int move);

/* Task roots: a spawned task's capture record
 * is rooted by the task, from avant_spawn_h until the task's function has
 * returned, instead of pinned by the generated code until the join. A
 * root is a node in the task's own C memory (O(1) to add and drop, no
 * pin entry); every collection traces OBJ from it and rewrites the root
 * when the record moves (before the safepoint handshake the record was held in
 * place while rooted, because the worker read it while other threads
 * collected); the worker reads the record from the root. After the
 * drop the record is an ordinary object: a finished task's record dies
 * with its last reference, joined or not. Hidden; add and drop take the
 * world lock and never collect. */
typedef struct AvantGcTaskRoot {
  void *obj;
  struct AvantGcTaskRoot *prev;
  struct AvantGcTaskRoot *next;
} AvantGcTaskRoot;
__attribute__((visibility("hidden"))) void avant_gc_task_root_add(AvantGcTaskRoot *r, void *obj);
__attribute__((visibility("hidden"))) void avant_gc_task_root_drop(AvantGcTaskRoot *r);

/* RC1's handle scopes (the contract above). A frame of the
 * thread's chain, the type every frame has (avant_gc_internal.h calls it
 * Frame): generated code's frames live in its own stack frames
 * (avant_gc_frame_enter), user C's come from avant_gc_enter's
 * free list, a scope's lives in the C function's own stack frame.
 *
 * Two layouts share the chain, told apart by the second word. A record
 * generated code links holds its root words in place: { prev, desc }
 * and, right after those two words, the function's slot locals
 * themselves (avant_rt.h). desc's low two bits are not both clear: an
 * odd desc (AVANT_GC_FRAME_INPLACE) is an inline map, bit i + 1 set when
 * word i after the header is a root word; a desc whose low two bits are
 * 2 (AVANT_GC_FRAME_MAPPED) is the address plus 2 of a constant
 * AvantGcFrameMap listing the root words. Only prev and desc
 * of such a record are AvantGcFrame fields; n, cap and scope are the
 * function's own locals and mean nothing. Every other record (user C's,
 * a scope's, and the frames of a compiler built before the in-place
 * layout) is an AvantGcFrame with a slot array: slots is the array (8-byte
 * aligned or null, so desc's low two bits are clear), n its slots in use, and
 * scope 0 for such a generated frame, AVANT_GC_SCOPE_OPEN for an open
 * scope (the NOGC bit, a scope's no-GC region in a shared program, went
 * with the safepoint handshake), AVANT_GC_FRAME_C for a user frame.
 * avant_gc_top is the thread's innermost frame (ABI: generated code
 * links its stack frame records itself, avant_rt.h; user C opens frames
 * with avant_gc_enter and avant_gc_root_begin). */
typedef struct AvantGcFrame {
  struct AvantGcFrame *prev;
  void ***slots;
  uint32_t n;
  uint32_t cap;
  uint32_t scope;
} AvantGcFrame;
#define AVANT_GC_SCOPE_OPEN 1u
/* The low bit of an in-place record's inline desc, and the low two bits
 * of a desc that is a map's address plus 2 (the map is 8-byte aligned). */
#define AVANT_GC_FRAME_INPLACE 1u
#define AVANT_GC_FRAME_MAPPED 2u
/* An in-place record's map when its words do not fit an inline desc
 * (more than 62 words after the header): n root words, at the word
 * indices word[0..n) after the header. */
typedef struct AvantGcFrameMap {
  uint64_t n;
  uint32_t word[];
} AvantGcFrameMap;
/* A frame avant_gc_enter opened (user C's): the only kind avant_gc_root
 * and avant_gc_root_begin register slots in. Its slot array is the
 * runtime's own; a generated frame's record and a scope's array live in
 * a stack. */
#define AVANT_GC_FRAME_C 2u
extern __thread AvantGcFrame *avant_gc_top;
void avant_gc_frame_enter(AvantGcFrame *frame);
void avant_gc_frame_leave(AvantGcFrame *frame);

static inline void avant_gc_scope_open_(AvantGcFrame *f, void ***slots, uint32_t cap) {
  f->prev = avant_gc_top;
  f->slots = slots;
  f->n = 0;
  f->cap = cap;
  f->scope = AVANT_GC_SCOPE_OPEN;
  avant_gc_top = f;
}

static inline void avant_gc_scope_close_(AvantGcFrame *f) {
  if (f->scope & AVANT_GC_SCOPE_OPEN) {
    avant_gc_top = f->prev;
    f->scope = 0;
  }
}

/* AVANT_GC_SCOPE(n) declares the scope gc_scope_ with n slots and opens
 * it; the scope closes when the declaring C block ends (cleanup) or at
 * AVANT_GC_UNSCOPE(), whichever comes first. AVANT_GC_ROOT(i, &x)
 * registers the local x as slot i (in order: 0, 1, ...). */
#define AVANT_GC_SCOPE(N)                                                           \
  void **gc_scope_slots_[(N)];                                                      \
  AvantGcFrame gc_scope_ __attribute__((cleanup(avant_gc_scope_close_)));           \
  avant_gc_scope_open_(&gc_scope_, gc_scope_slots_, (N))
#define AVANT_GC_ROOT(I, P)                                                         \
  do {                                                                              \
    gc_scope_slots_[(I)] = (void **)(P);                                            \
    gc_scope_.n = (uint32_t)(I) + 1u;                                               \
  } while (0)
#define AVANT_GC_UNSCOPE() avant_gc_scope_close_(&gc_scope_)

/* Runtime C allocates through avant_alloc itself, as generated code and
 * user C do (it once went through a wrapper, avant_alloc_c,
 * that carried the stress point of AVANT_GC_STRESS=1; the stress point is
 * avant_alloc's own now, so every allocation has it). */

/* An allocation past one object's storage (UINT32_MAX bytes, the 32-bit
 * size of the object header): a trap naming the bytes asked for. Reached
 * by Array(T).new(n) of wide elements, whose generated check stops only
 * a count past the 32-bit size (avant_rt_traps.c). */
__attribute__((visibility("hidden"), noreturn, cold)) void avant_trap_object_size(uint64_t nbytes);

#endif
