# Avant Collector & Runtime Invariants

Technical contracts between the Avant compiler (`compiler/mir/`, `compiler/llvm/emit_gc.av`) and the C runtime (`runtime/avant_gc*.c`, `runtime/avant_gc.h`). Any change to the collector, emitter, or C runtime must preserve these invariants and pass `AVANT_GC_VERIFY=1` and `AVANT_GC_STRESS=1`.

## Runtime-C Contract (RC1–RC5)

Conservative C-stack scanning is retired. Every C runtime function that can trigger a collection must obey:

- **RC1 (Rooting):** Every Avant heap pointer live across a potentially-collecting call must be registered in a frame scope (`AVANT_GC_SCOPE` / `AVANT_GC_ROOT`) or pinned.
- **RC2 (Derived pointers):** Recompute any interior pointer (e.g. a buffer element or string byte pointer) after any potentially-collecting call, because evacuation may move the owning object.
- **RC3 (Write barriers):** Any store of a reference into a heap object requires a write barrier (`avant_barrier` or `avant_barrier_slot_young`) unless the holder is guaranteed fresh/open since the last collecting call.
- **RC4 (Native windows):** Blocking C calls must enter a native window (`avant_gc_native_begin` / `avant_gc_native_end`) with heap arguments pinned, and if running on a task-pool worker, give back their pool run (`avant_task_run_give` / `avant_task_run_take`) so waiting tasks never starve the pool. Never trigger a collection from a C callback frame that holds unrooted Avant heap pointers.
- **RC5 (Barrier before store):** Any runtime C store that overwrites a reference word of a pre-existing object must execute the barrier *before* the store, never after. Functions that only remove or rearrange references (clear, delete/shift, sort, reverse) must call `avant_gc_overwrite` before mutating. `tools/gc-lint.sh` checks this statically and `AVANT_GC_VERIFY=1` checks it dynamically.

## The Field Rule

Every reference-typed field (every word named by a type map, and every slot of a carded buffer) must hold `NULL`, the exact start address of a heap object, or a static address — never an interior address inside a heap object. Root slots, runtime-held slots, task roots, pins, and the keep list may hold interior addresses; fields may not. Every `String` or `String?` returned from a C `fun` passes through `avant_c_str`, which copies any interior heap pointer before it can reach a field.

## Frame Records & Root Walking

- A function with no root slots links no frame record, except for thread-entry first frames (`main`, C callback thunks `#cb`, task thunks), which always link a record so the thread is registered with the collector and heap-initialized (enforced by MIR verifier rule V16).
- Every root walker reads frame records exclusively through `EACH_FRAME`, `EACH_SLOT_OF`, and `EACH_FRAME_SLOT` in `runtime/avant_gc_internal.h`.
- A local's frame slot keeps its object alive only until the local's last use (and across a call it is passed to), not until function return; the frame clears the slot when a collection can occur before the slot is overwritten.

## Inline Allocation & Lazy Start Bits

- Generated code allocates inline without a runtime call when `avant_gc_bump + aligned_size <= limit`, then writes the header and zeroes the payload.
- **Limit zero:** The runtime publishes a `NULL` limit (`avant_gc_limit` for unshared modules, `avant_gc_limit_mt` for shared modules) whenever inline allocation is disallowed (no hole, no-GC region, pending collection, nursery disabled, mature-allocating thread, or multi-threaded transition).
- **Derived counters:** Single-mutator allocation counters are derived lazily from `GcThread.mark` via `gc_alloc_sync`. Any runtime entry reading allocation counters, `Block.bump`, or start bits must call `gc_alloc_sync` first.
- **Lazy start bits:** Single-mutator inline objects receive start bits lazily (at young promotion, full mark, `gc_lazy_touch`, or transition to multi-threaded mode). Every lookup by start bits (`gc_is_heap_payload`, `gc_object_payload`, `gc_foreach_block_object`) calls `gc_lazy_touch`. Shrinking a block object in place is only permitted through `avant_gc_shrink`, which writes a filler header.
- **Testing inline sites:** Under `AVANT_GC_STRESS=1`, allocations route through `__avant_alloc_slow`; individual emitted inline sites are exercised without stress mode and verified by `AVANT_GC_VERIFY=1` (with `GC_POISON` hole filling).

## Young Collection, Evacuation & Complete Collection Proof

- **Noted list tags:** Young evacuation tags noted entries with `NOTED_SURV` (promoted young object), `NOTED_FIX` (holder whose scan met a promoted object), and `NOTED_MOVED` (forwarded copy address). Changes to tracing must preserve noted-list order.
- **Dense young blocks:** When >50% of young bytes survive a collection that saw ≥50% of its budget, pure young blocks with >7/8 live lines age in place on the first consecutive dense collection (`SPLUS_AGE_HERE`) and promote in place on the second.
- **Complete collection proof (`avant_gc_proof.c`):** Single-threaded full collections first check whether any old object could have died since the last full collection (using the barrier overwrite log). When the proof holds, the collection downgrades to a young collection. Set `AVANT_GC_PROOF=0` in tests or benchmarks that require a full trace of an unchanged heap.

## Collector Diagnostic Environment Variables

- `AVANT_GC_VERIFY=1` — Enables stale-reference, field-rule, start-bit, poison, and barrier-order verification (must stay silent under load).
- `AVANT_GC_STRESS=1` / `AVANT_GC_STRESS_AGE=N` — Forces collection before every allocation (and keeps young objects young for `N` collections).
- `AVANT_GC_STATS=1` — Prints allocation, collection, and proof statistics at exit.
- `AVANT_YOUNG_MB=N` — Pins the young generation threshold in MiB.
- `AVANT_NURSERY=0` — Disables the copying nursery.
- `AVANT_GC_PROOF=0` — Forces full collections to trace even when the no-old-death proof holds.
- `AVANT_CHECK_VERDICTS=1` — Keeps compiler-elided bounds/overflow/nil checks active at runtime and traps if any proven assumption fails.
