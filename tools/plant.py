#!/usr/bin/env python3
"""The planted-defect campaign's engine; tools/plant.sh is its front and
documents it (the kinds, the detectors, the costs). Run it through
plant.sh: python3 -I tools/plant.py COMMAND ...

It finds the plant sites in the sources (C by lines, as clang-format
writes the runtime, with comments and literals masked; Avant by lines),
patches one site in a copy, and rebuilds only what the patched unit
feeds by replaying the commands runtime/build.sh itself ran in one
traced build (prepare), so the tool never carries a copy of the build's
flags or merges.
"""
import hashlib
import json
import os
import re
import resource
import shlex
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
WT = os.path.dirname(HERE)

# ---------------------------------------------------------------- sources

# The units outside the collector (barrier, overwrite, moved, root and
# scope sites): runtime/avant_*.c but the collector's avant_gc_*.c and the
# compiler's own avant_llvm.c (no program links it).
def runtime_units():
    d = os.path.join(WT, "runtime")
    return sorted(f for f in os.listdir(d)
                  if f.startswith("avant_") and f.endswith(".c")
                  and not f.startswith("avant_gc_") and f != "avant_llvm.c")


def read(path):
    with open(path, encoding="utf-8", errors="surrogateescape") as f:
        return f.read()


def write(path, text):
    # A fresh file, never a write through a hard link into the base.
    if os.path.lexists(path):
        os.unlink(path)
    with open(path, "w", encoding="utf-8", errors="surrogateescape") as f:
        f.write(text)


def mask_c(src):
    """SRC with comments and the insides of string and character
    literals blanked (newlines kept), so offsets stay the source's."""
    out = list(src)
    n = len(src)
    i = 0

    def blank(a, b):
        for k in range(a, b):
            if out[k] != "\n":
                out[k] = " "

    while i < n:
        if src.startswith("/*", i):
            j = src.find("*/", i + 2)
            j = n if j < 0 else j + 2
            blank(i, j)
            i = j
        elif src.startswith("//", i):
            j = src.find("\n", i)
            j = n if j < 0 else j
            blank(i, j)
            i = j
        elif src[i] in "\"'":
            q = src[i]
            j = i + 1
            while j < n and src[j] != q and src[j] != "\n":
                j += 2 if src[j] == "\\" else 1
            blank(i + 1, min(j, n))
            i = j + 1
        else:
            i += 1
    return "".join(out)


ATTR = re.compile(r"__attribute__\s*\(\((?:[^()]|\([^()]*\))*\)\)")
CALLNAME = re.compile(r"([A-Za-z_]\w*)\s*\(")


def c_functions(masked):
    """Per line (0-based) the name of the function or macro it lies in
    ('' outside), and the line each function starts on: a function starts
    at a column-0 line with a parenthesis that is not a declaration and
    ends at the next column-0 '}' (tools/gc-lint.sh reads C the same way);
    a #define's continued lines belong to '#NAME'."""
    lines = masked.split("\n")
    owner = [""] * len(lines)
    start = {}
    cur = ""
    in_macro = ""
    for k, ln in enumerate(lines):
        if in_macro:
            owner[k] = in_macro
            if not ln.rstrip().endswith("\\"):
                in_macro = ""
            continue
        m = re.match(r"#\s*define\s+(\w+)", ln)
        if m:
            if ln.rstrip().endswith("\\"):
                in_macro = "#" + m.group(1)
                owner[k] = in_macro
            continue
        if cur:
            owner[k] = cur
            if ln.startswith("}"):
                cur = ""
            continue
        if ln and not ln[0].isspace() and ln[0] not in "#}/*" and "(" in ln and not ln.rstrip().endswith(";"):
            m = CALLNAME.search(ATTR.sub("", ln))
            if m:
                cur = m.group(1)
                start[cur] = k
                owner[k] = cur
    return owner, start


def close_paren(masked, i):
    """The index just after the ')' matching the '(' at I."""
    depth = 0
    n = len(masked)
    while i < n:
        c = masked[i]
        if c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if depth == 0:
                return i + 1
        i += 1
    raise ValueError("unbalanced parenthesis")


def split_args(masked, a, b):
    """The (start, end) spans of the top-level arguments between A and B
    (the parentheses' insides)."""
    spans = []
    depth = 0
    s = a
    for k in range(a, b):
        c = masked[k]
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
        elif c == "," and depth == 0:
            spans.append((s, k))
            s = k + 1
    spans.append((s, b))
    return spans


def line_of(src, off):
    return src.count("\n", 0, off)


# ---------------------------------------------------------------- the curated tables

# card: the collector's card marks, remembered-set insertions and the
# barrier's own slow-path decisions. Each entry is a defect one real edit
# could make: (name, file, function, the pattern of the text it changes,
# the new text, what the line protects). The pattern must match exactly
# one place in the function (find_in_body: its tokens and placeholders).
CARD = [
    ("slot_ptrs_card", "runtime/avant_gc_remset.c", "avant_barrier_slot",
     "gc_card_mark(gc_card_index(%V));", "(void)0;",
     "a store into a mature large pointer buffer marks the slot's card; without it the young collection, which reads only marked cards, misses the young reference"),
    ("slot_ptrs_outside_all", "runtime/avant_gc_remset.c", "avant_barrier_slot",
     "gc_hdr_or(%V, AVANT_FLAG_CARD_ALL);", "(void)0;",
     "a slot outside the pointer buffer counts every card"),
    ("slot_ptrs_rem", "runtime/avant_gc_remset.c", "avant_barrier_slot",
     "barrier_carded_rem(%V, %V);", "(void)0;",
     "the pointer buffer whose card was marked joins the remembered set (REMC)"),
    ("slot_span_first", "runtime/avant_gc_remset.c", "barrier_slot_span",
     "gc_card_mark(%V);", "(void)0;",
     "an element store into a carded element buffer marks the slot's card"),
    ("slot_span_rest", "runtime/avant_gc_remset.c", "barrier_slot_span",
     "gc_card_mark(++c);", "++c;",
     "an element whose reference words cross a card boundary marks every card of its span"),
    ("slot_span_outside_all", "runtime/avant_gc_remset.c", "barrier_slot_span",
     "gc_hdr_or(%V, AVANT_FLAG_CARD_ALL);", "(void)0;",
     "a slot outside the element buffer counts every card"),
    ("slot_span_rem", "runtime/avant_gc_remset.c", "barrier_slot_span",
     "barrier_carded_rem(%V, %V);", "(void)0;",
     "the element buffer whose cards were marked joins the remembered set"),
    ("slot_span_plain", "runtime/avant_gc_remset.c", "barrier_slot_span",
     "avant_barrier(%V);", "(void)0;",
     "a mature large object that is not carded is remembered whole by the slot barrier"),
    ("carded_rem_add", "runtime/avant_gc_remset.c", "barrier_carded_rem",
     "rem_add_bit(%V, AVANT_FLAG_REMC);", "(void)0;",
     "a carded buffer's first store since the set was emptied adds it to the set"),
    ("bulk_card_all", "runtime/avant_gc_remset.c", "avant_barrier",
     "gc_hdr_or(%V, AVANT_FLAG_CARD_ALL);", "(void)0;",
     "a carded buffer barriered without a slot (a bulk copy or fill) counts every card as marked"),
    ("bulk_carded_rem", "runtime/avant_gc_remset.c", "avant_barrier",
     "rem_add_bit(%V, AVANT_FLAG_REMC);", "(void)0;",
     "a carded buffer barriered without a slot joins the remembered set"),
    ("bulk_skip_remc", "runtime/avant_gc_remset.c", "avant_barrier",
     "if (%F & AVANT_FLAG_REM) {", "if (%F & (AVANT_FLAG_REM | AVANT_FLAG_REMC)) {",
     "only a holder remembered whole skips the barrier: one remembered by its cards still needs every card counted on a bulk store"),
    ("skip_large", "runtime/avant_gc_remset.c", "avant_barrier",
     "if (%F & AVANT_FLAG_YOUNG) {", "if (%F & (AVANT_FLAG_YOUNG | AVANT_FLAG_LARGE)) {",
     "only a young holder skips the barrier (a large mature one must be remembered)"),
    ("old_holder_rem", "runtime/avant_gc_remset.c", "avant_barrier",
     "rem_add(%V);", "(void)0;",
     "an old holder's first store since the last young collection remembers it"),
    ("rem_bit_push", "runtime/avant_gc_remset.c", "rem_add_bit",
     "rem_push(&gc_heap.remset, &gc_heap.rem_n, &gc_heap.rem_cap, %V);", "(void)0;",
     "a holder whose remembered bit is set is in the set (one thread, or a collection)"),
    ("rem_buf_push", "runtime/avant_gc_remset.c", "rem_add_bit",
     "rem_push(&gc_thread.rembuf, &gc_thread.rembuf_n, &gc_thread.rembuf_cap, %V);", "(void)0;",
     "in a shared program the thread that set the bit appends the holder to its buffer, merged into the set at the next pause"),
    ("keep_young_holders", "runtime/avant_gc_remset.c", "gc_rem_keep_young_holders",
     "rem_add(%V);", "(void)0;",
     "a holder of a young large object that stays young after a young collection is remembered"),
    ("keep_large_card_all", "runtime/avant_gc_remset.c", "gc_rem_keep_large_holders",
     "%V->flags |= AVANT_FLAG_CARD_ALL;", "(void)0;",
     "after a full collection that left young buffers young, a carded holder counts every card"),
    ("keep_large_remc", "runtime/avant_gc_remset.c", "gc_rem_keep_large_holders",
     "rem_add_bit(%V, AVANT_FLAG_REMC);", "(void)0;",
     "after a full collection that left young buffers young, a carded holder of one is remembered"),
    ("keep_large_rem", "runtime/avant_gc_remset.c", "gc_rem_keep_large_holders",
     "rem_add_bit(%V, AVANT_FLAG_REM);", "(void)0;",
     "after a full collection that left young buffers young, a holder of one is remembered"),
    ("settle_scan_remark", "runtime/avant_gc_remset.c", "gc_cards_settle",
     "gc_heap.cards[%V] = 1;", "(void)0;",
     "a card read by its marks is marked again while one of its slots still names a young object"),
    ("settle_all_mark", "runtime/avant_gc_remset.c", "gc_cards_settle",
     "gc_heap.cards[gc_card_index(%V)] = 1;", "(void)0;",
     "a buffer scanned whole has the card of each slot naming a young object marked"),
    ("settle_rem", "runtime/avant_gc_remset.c", "gc_cards_settle",
     "rem_add_bit(%V, AVANT_FLAG_REMC);", "(void)0;",
     "a carded buffer with a marked card after a young collection stays remembered"),
    ("scrub_card_all", "runtime/avant_gc_remset.c", "gc_rem_full_scrub",
     "%V->flags |= AVANT_FLAG_CARD_ALL;", "(void)0;",
     "a carded entry kept by a full collection counts every card (defragmentation moved what its cards said)"),
    ("scrub_drops_live", "runtime/avant_gc_remset.c", "gc_rem_full_scrub",
     "!rem_names_young(obj)", "1",
     "the full collection's scrub keeps a live holder that still names a young object"),
    ("moved_card_all", "runtime/avant_gc_remset.c", "avant_gc_moved",
     "gc_hdr_or(%V, AVANT_FLAG_CARD_ALL);", "(void)0;",
     "references moved within a carded buffer (a sort, a reverse) make every card count"),
    ("at_barrier", "runtime/avant_gc_remset.c", "avant_barrier_at",
     "avant_barrier(%V);", "(void)0;",
     "a store through an address inside a heap object remembers that object"),
    ("trace_rem_card_all", "runtime/avant_gc_sticky.c", "trace_object",
     "if (from_mature && (%F & AVANT_FLAG_REMC) && !(%F & AVANT_FLAG_CARD_ALL)) {", "if (from_mature && (%F & AVANT_FLAG_REMC)) {",
     "a remembered buffer whose every card counts is traced whole, not by its marked cards"),
    ("rem_scan_card_all", "runtime/avant_gc_sticky.c", "trace_all",
     "int carded = (%F & AVANT_FLAG_REMC) && !(%F & AVANT_FLAG_CARD_ALL);", "int carded = (%F & AVANT_FLAG_REMC) != 0;",
     "a remembered set entry whose every card counts is scanned whole, not by its marked cards"),
]

# emitter: the barriers the compiler writes. compiler/llvm/emit_gc.av's
# forms, each removed or weakened (the same fields as CARD's); the
# barrier statements compiler/mir/ inserts are found, not listed.
EMIT = [
    ("holder_call", "compiler/llvm/emit_gc.av", "ll_barrier_call",
     'e.line("call void @avant_barrier(ptr ${%V}) #2")', "",
     "the holder form of the barrier call (a store that is not an element of the holder's buffer) is emitted"),
    ("slot_call", "compiler/llvm/emit_gc.av", "ll_barrier_call",
     'e.line("call void @avant_barrier_slot(ptr ${%V}, ptr ${%V}) #2")', "",
     "the slot form of the barrier call (an element store: a large pointer buffer marks the slot's card) is emitted"),
    ("inline_test_skips_old", "compiler/llvm/emit_gc.av", "ll_barrier",
     'e.line("${%V} = icmp ugt i16 ${%V}, -32768")', 'e.line("${%V} = icmp uge i16 ${%V}, -32768")',
     "the inline test skips the call only for a heap holder that is young or remembered, not for every heap holder"),
    ("nil_store_as_any", "compiler/llvm/emit_gc.av", "ll_barrier_stores_nil",
     "return a.kind == mok_null", "return true",
     "only a store of nil takes the barrier that tests the store log alone"),
    ("barrier_at_call", "compiler/llvm/emit_gc.av", "ll_barrier_at",
     'e.line("call void @avant_barrier_at(ptr ${%V}) #2")', "",
     "the unknown-holder form (a store through an address that may be inside an object) is emitted"),
    ("birth_barrier", "compiler/llvm/emit_gc.av", "ll_alloc_birth",
     'e.line("call void @avant_barrier(ptr ${%V}) #2")', "",
     "an allocation's slow-path result that serves an open-holder store is barriered at birth (only the inline path is sure to return a young object)"),
    ("push_slot_call", "compiler/llvm/emit_gc.av", "ll_array_push",
     'e.line("call void @avant_barrier_slot(ptr ${%V}, ptr ${%V}) #2")', "",
     "the inline push of a reference barriers the buffer's slot before the store"),
    ("push_test_skips_old", "compiler/llvm/emit_gc.av", "ll_array_push",
     'e.line("${%V} = icmp ule i16 ${%V}, -32768")', 'e.line("${%V} = icmp ult i16 ${%V}, -32768")',
     "the inline push's test takes the barrier for a heap buffer that is neither young nor remembered"),
    ("init_receiver_barrier", "compiler/mir/fresh.av", "mir_fresh_init_barriers",
     "out.push(bst)", "",
     "every call of an initialize gets a barrier on its receiver unless one is there, so the receiver is open"),
]

# atomic: the accesses a mutator makes to a word another thread may change
# at the same time (a header's flag bits, the committed size, a block's
# start words), atomic so that the barrier, the pin and the allocation
# paths are free of data races; each plant makes one of them a plain
# access, or a read-modify-write of two plain accesses. On one thread a
# plant changes nothing (the instructions are the same on x86-64, or a
# plain or replaces an atomic one): only a race detector sees it, so the
# kind's detector is ThreadSanitizer over the suite's threaded files
# (tsan; tsan-code with the program's code instrumented too, for the
# compiler's own atomics).
ATOMIC = [
    ("hdr_or_plain", "runtime/avant_gc_remset.c", "gc_hdr_or",
     "__atomic_fetch_or(&%V->flags, %V, __ATOMIC_RELAXED);", "%1->flags |= %2;",
     "a mutator's change of a header's flag bits (REM, REMC, CARD_ALL, PINNED) is one atomic or: a plain one loses another thread's bit set at the same time"),
    ("hdr_and_plain", "runtime/avant_gc_remset.c", "gc_hdr_and",
     "__atomic_fetch_and(&%V->flags, %V, __ATOMIC_RELAXED);", "%1->flags &= %2;",
     "a mutator's clearing of a header's flag bits is one atomic and"),
    ("rem_bit_rmw_plain", "runtime/avant_gc_remset.c", "rem_add_bit",
     "%V = __atomic_fetch_or(&%V->flags, %V, __ATOMIC_RELAXED);", "%1 = %2->flags; %2->flags = (uint16_t)(%1 | %3);",
     "the one thread that sets a holder's remembered bit appends it: the bit is set by one atomic or, whose old value says which thread set it"),
    ("rem_bit_test_plain", "runtime/avant_gc_remset.c", "rem_add_bit",
     "avant_hdr_flags(%V) & %V", "%1->flags & %2",
     "the remembered bit's first test in a shared program is an atomic load"),
    ("barrier_flags_plain", "runtime/avant_gc_remset.c", "avant_barrier",
     "%V = avant_hdr_flags(%V);", "%1 = %2->flags;",
     "the barrier reads its holder's flags by one atomic load"),
    ("barrier_remc_plain", "runtime/avant_gc_remset.c", "avant_barrier",
     "!(avant_hdr_flags(%V) & AVANT_FLAG_REMC)", "!(%1->flags & AVANT_FLAG_REMC)",
     "the barrier's second read of the carded bit, after the lookup, is an atomic load"),
    ("carded_rem_plain", "runtime/avant_gc_remset.c", "barrier_carded_rem",
     "!(avant_hdr_flags(%V) & AVANT_FLAG_REMC)", "!(%1->flags & AVANT_FLAG_REMC)",
     "the slot barrier's test of the carded bit is an atomic load"),
    ("slot_flags_plain", "runtime/avant_gc_remset.c", "avant_barrier_slot",
     "(avant_hdr_flags(%V) & (", "(%1->flags & (",
     "the slot barrier reads its holder's flags by one atomic load"),
    ("slot_committed_plain", "runtime/avant_gc_remset.c", "avant_barrier_slot",
     "gc_committed()", "gc_heap.committed",
     "the slot barrier reads the committed size by an acquire load (another thread's allocation may commit a chunk meanwhile)"),
    ("moved_flags_plain", "runtime/avant_gc_remset.c", "avant_gc_moved",
     "(avant_hdr_flags(%V) & (", "(%1->flags & (",
     "the moved-references report reads the buffer's flags by one atomic load"),
    ("slot_card_plain", "runtime/avant_gc_remset.c", "avant_barrier_slot",
     "gc_card_mark(gc_card_index(%V));", "gc_heap.cards[gc_card_index(%1)] = 1;",
     "a store's mark of a pointer buffer's card is a relaxed atomic byte store: threads mark the cards of one buffer without a lock (a .parallel's results)"),
    ("span_card_plain", "runtime/avant_gc_remset.c", "barrier_slot_span",
     "gc_card_mark(%V);", "gc_heap.cards[%1] = 1;",
     "an element store's mark of its first card is a relaxed atomic byte store"),
    ("commit_store_plain", "runtime/avant_gc_heap.c", "commit_new_chunk",
     "__atomic_store_n(&gc_heap.committed, %E, __ATOMIC_RELEASE);", "gc_heap.committed = %1;",
     "a new chunk's committed size is stored with release order, after its side tables (a lookup that passes the bound reads committed memory)"),
    ("pin_flags_plain", "runtime/avant_gc_roots.c", "pin_locked",
     "avant_hdr_flags(%V) & AVANT_FLAG_PINNED", "%1->flags & AVANT_FLAG_PINNED",
     "a pin reads the object's pinned bit by an atomic load"),
    ("alloc_start_plain", "runtime/avant_gc_alloc.c", "bump_take",
     "set_start_mt(%V, %V);", "set_start(%1, %2);",
     "an allocation sets its object's start bit by relaxed atomic accesses to the block's start word, which other threads' lookups read"),
    ("tl_start_plain", "runtime/avant_gc_alloc.c", "tl_bump",
     "set_start_mt(%V, (size_t)(%V - %V->base));", "set_start(%1, (size_t)(%2 - %3->base));",
     "a shared program's allocation without the world lock (the thread's own hole) sets its object's start bit by relaxed atomic accesses to the block's start word, which other threads' lookups read"),
    ("overflow_start_plain", "runtime/avant_gc_alloc.c", "young_overflow",
     "set_start_mt(%V, (size_t)(%V - %V->base));", "set_start(%1, (size_t)(%2 - %3->base));",
     "an allocation in the overflow block (a young object past a line) sets its start bit by relaxed atomic accesses"),
    ("settle_ctr_plain", "runtime/avant_gc_alloc.c", "gc_tl_settle",
     "gc_ctr_add(&avant_g_stats.allocated_bytes, %V);", "avant_g_stats.allocated_bytes += %1;",
     "a thread's allocated bytes join the program's count by a relaxed atomic add, which another thread's avant_gc_stats reads without the lock"),
    ("peak_store_plain", "runtime/avant_gc_alloc.c", "gc_note_peak",
     "__atomic_store_n(&avant_g_stats.peak_heap, %E, __ATOMIC_RELAXED);", "avant_g_stats.peak_heap = %1;",
     "the heap's peak is stored by a relaxed atomic store, read by another thread's avant_gc_stats"),
    ("stats_alloc_plain", "runtime/avant_gc_stats.c", "avant_gc_stats",
     "gc_ctr_get(&avant_g_stats.allocated_bytes)", "avant_g_stats.allocated_bytes",
     "avant_gc_stats reads the allocated bytes, which other threads' allocations add to, by a relaxed atomic load"),
    ("stats_peak_plain", "runtime/avant_gc_stats.c", "avant_gc_stats",
     "gc_ctr_get(&avant_g_stats.peak_heap)", "avant_g_stats.peak_heap",
     "avant_gc_stats reads the heap's peak, which another thread's allocation may raise, by a relaxed atomic load"),
    ("barrier_load_plain", "compiler/llvm/emit_gc.av", "ll_barrier",
     'e.line("${%V} = load atomic i16, ptr ${%V} monotonic, align 2")', 'e.line("${%1} = load i16, ptr ${%2}, align 2")',
     "the inline barrier's load of the holder's flags is atomic (monotonic)"),
    ("push_load_plain", "compiler/llvm/emit_gc.av", "ll_array_push",
     'e.line("${%V} = load atomic i16, ptr ${%V} monotonic, align 2")', 'e.line("${%1} = load i16, ptr ${%2}, align 2")',
     "the inline push's load of the buffer's flags is atomic (monotonic)"),
    ("pop_load_plain", "compiler/llvm/emit_gc.av", "ll_array_pop",
     'e.line("${%V} = load atomic i16, ptr ${%V} monotonic, align 2")', 'e.line("${%1} = load i16, ptr ${%2}, align 2")',
     "the inline pop's load of the buffer's flags is atomic (monotonic)"),
    ("start_bit_store_plain", "compiler/llvm/emit_gc.av", "ll_alloc_start_bit",
     'e.line("store atomic i64 ${%V}, ptr ${%V} monotonic, align 8")', 'e.line("store i64 ${%1}, ptr ${%2}, align 8")',
     "the inline allocation's store of its block's start word is atomic (monotonic)"),
    ("poll_load_plain", "compiler/llvm/emit_gc.av", "ll_gc_poll",
     'e.line("${%V} = load atomic volatile i32, ptr @avant_gc_requested monotonic, align 4")', 'e.line("${%1} = load volatile i32, ptr @avant_gc_requested, align 4")',
     "the safepoint poll's load of the request flag is atomic (monotonic)"),
]

MIR_SKIP = {"selftest.av", "example.av"}


class Site:
    def __init__(self, sid, kind, file, line, func, text, patch, note=""):
        self.id = sid
        self.kind = kind
        self.file = file          # relative to the checkout
        self.line = line          # 1-based
        self.func = func
        self.text = text
        self.patch = patch        # source text -> planted text
        self.note = note


def ident(s):
    return re.sub(r"[^A-Za-z0-9_.-]", "_", s)


def c_sites():
    """barrier, overwrite, moved, root and scope sites of the units
    outside the collector."""
    sites = []
    units = runtime_units()
    srcs = {u: read(os.path.join(WT, "runtime", u)) for u in units}
    masked = {u: mask_c(s) for u, s in srcs.items()}
    # Local barrier wrappers: a function of these units with "barrier" in
    # its name (arr_barrier_slots, xkey_barrier).
    wrappers = set()
    for u in units:
        _, start = c_functions(masked[u])
        wrappers.update(f for f in start if "barrier" in f)
    barrier_names = ["avant_barrier", "avant_barrier_slot", "avant_barrier_slot_young", "avant_barrier_at"] + sorted(wrappers)
    forms = [("barrier", n) for n in barrier_names] + [
        ("overwrite", "avant_gc_overwrite"), ("moved", "avant_gc_moved"),
        ("root", "AVANT_GC_ROOT"), ("root", "avant_gc_add_root"), ("root", "avant_gc_task_root_add"),
        ("scope", "AVANT_GC_SCOPE")]
    pat = re.compile(r"\b(" + "|".join(re.escape(n) for _, n in forms) + r")\s*\(")
    kind_of = {n: k for k, n in forms}
    for u in units:
        src, m = srcs[u], masked[u]
        owner, start = c_functions(m)
        lines = src.split("\n")
        count = {}
        for mt in pat.finditer(m):
            name = mt.group(1)
            ln = line_of(m, mt.start())
            func = owner[ln]
            if not func:
                continue
            if not func.startswith("#") and start.get(func) == ln:
                continue  # the definition's own line
            line_text = m.split("\n")[ln]
            if line_text and not line_text[0].isspace():
                continue  # a declaration at column 0
            kind = kind_of[name]
            key = (kind, func)
            n = count.get(key, 0)
            count[key] = n + 1
            sid = ident("%s.%s.%s.%d" % (kind, u[:-2].replace("avant_", "", 1), func.lstrip("#"), n))
            a = mt.end() - 1
            b = close_paren(m, a)
            patch = make_c_patch(kind, name, a, b, m, src, func, start)
            if patch is None:
                continue
            sites.append(Site(sid, kind, "runtime/" + u, ln + 1, func, lines[ln].strip(), patch))
    return sites


def make_c_patch(kind, name, a, b, m, src, func, start):
    """The patch of one call NAME( at A .. B (just after its ')')."""
    begin = a - len(name)
    while m[begin:a].rstrip() != name:
        begin -= 1
    nl = src.count("\n", begin, b)

    def removed(text):
        return text[:begin] + "(void)0" + "\n" * nl + text[b:]

    if kind in ("barrier", "overwrite", "moved"):
        return removed
    if kind == "scope":
        nexpr = src[a + 1:b - 1]

        def scope(text):
            # The declarations stay (the AVANT_GC_ROOT lines compile and
            # the cleanup's close sees no open scope); the frame is never
            # linked into the thread's chain.
            return text[:begin] + "void **gc_scope_slots_[(%s)]; AvantGcFrame gc_scope_ = {0}%s" % (nexpr, "\n" * nl) + text[b:]
        return scope
    if kind == "root":
        args = split_args(m, a + 1, b - 1)
        if func.startswith("#"):
            return None  # no place for the dummy's declaration
        fline = start[func]
        if name == "avant_gc_task_root_add":
            r = src[args[0][0]:args[0][1]].strip()
            o = src[args[1][0]:args[1][1]].strip()

            def task(text):
                # The task's node holds the object (the worker reads it)
                # but is never linked into the collector's list; prev
                # names the node itself so its drop unlinks nothing else.
                return text[:begin] + "(void)((%s)->obj = (%s), (%s)->prev = (%s), (%s)->next = NULL)%s" % (r, o, r, r, r, "\n" * nl) + text[b:]
            return task
        s, e = args[-1] if name == "AVANT_GC_ROOT" else args[0]
        repl = "&plant_dummy_" if name == "AVANT_GC_ROOT" else "(void **)&plant_dummy_"

        def root(text):
            # The slot is registered, naming a dummy local instead of the
            # reference; the dummy is declared on the function's first
            # line, so no line moves.
            out = text[:s] + " " + repl + "\n" * text.count("\n", s, e) + text[e:]
            lines = out.split("\n")
            lines[fline] = "static void *plant_dummy_; " + lines[fline]
            return "\n".join(lines)
        return root
    return None


def curated_c(entry, kind):
    name, path, func, pat, new, note = entry
    src = read(os.path.join(WT, path))
    m = mask_c(src)
    owner, start = c_functions(m)
    if func not in start:
        raise SystemExit("plant: %s.%s: no function %s in %s" % (kind, name, func, path))
    lines = src.split("\n")
    f0 = start[func]
    f1 = f0
    while f1 + 1 < len(lines) and owner[f1 + 1] == func:
        f1 += 1
    lo = sum(len(x) + 1 for x in lines[:f0])
    hi = sum(len(x) + 1 for x in lines[:f1 + 1])
    return find_in_body(kind, name, path, func, src, m, lo, hi, pat, new, note)


# The table entries' patterns: what one real edit of the line could
# change (a variable renamed, the header's flags read through a helper or
# into a local, the line wrapped) does not stale an entry; a pattern names
# its line by its tokens, and must match exactly one place in its function.
#   %F  the header's flags however they are read: h->flags, oh->flags,
#       avant_hdr_flags(h), a local copy such as fl
#   %V  one identifier (a variable, a temporary's name)
#   %E  an expression (no ';', '{' or '}'), as short as the match allows
# Tokens (identifiers, numbers, placeholders, punctuation) may have any
# white space between them, and at least one between two words. In the
# new text a placeholder is what the pattern's placeholder of the same
# letter matched, in order (the first %F of the new text is the first %F
# of the pattern's match).
PLACE = {"F": r"(?:avant_hdr_flags\(\s*\w+\s*\)|\w+\s*->\s*flags|\w+)",
         "V": r"\w+",
         "E": r"[^;{}]+?"}
TOKEN = re.compile(r"%[FVE]|\w+|\S")


def pattern_re(pat):
    out = []
    prev_word = False
    for t in TOKEN.findall(pat):
        word = t[0] == "%" or t[0].isalnum() or t[0] == "_"
        if out:
            out.append(r"\s+" if (word and prev_word) else r"\s*")
        if t[0] == "%":
            out.append("(%s)" % PLACE[t[1]])
        else:
            out.append(re.escape(t))
        prev_word = word
    return re.compile("".join(out))


def fill(new, pat, mt):
    """NEW with each placeholder replaced by what the same letter's
    placeholder of PAT matched, in order."""
    got = {}
    for i, t in enumerate(re.findall(r"%[FVE]", pat)):
        got.setdefault(t, []).append(mt.group(i + 1))
    used = {}
    allg = [mt.group(i + 1) for i in range(len(re.findall(r"%[FVE]", pat)))]

    def one(m):
        t = m.group(0)
        if t[1].isdigit():
            return allg[int(t[1]) - 1]
        k = used.get(t, 0)
        used[t] = k + 1
        return got[t][k]
    return re.sub(r"%[FVE1-9]", one, new)


def find_in_body(kind, name, path, func, src, hay, lo, hi, pat, new, note):
    """The one place of PAT in SRC[LO:HI] (HAY: SRC as matched, with C's
    comments masked), as a Site; a pattern found nowhere or at more than
    one place stops the tool, so a table never plants the wrong line."""
    rx = pattern_re(pat)
    found = [mt for mt in rx.finditer(hay, lo, hi)]
    if len(found) != 1:
        where = ", ".join("line %d" % (line_of(src, mt.start()) + 1) for mt in found)
        raise SystemExit("plant: %s.%s: %r matches %s in %s of %s: the table is stale (one match is required)" % (
            kind, name, pat, ("%d places (%s)" % (len(found), where)) if found else "nothing", func, path))
    mt = found[0]
    k, old = mt.start(), src[mt.start():mt.end()]
    rep = fill(new, pat, mt)
    ln = line_of(src, k)

    def patch(text, k=k, old=old, rep=rep):
        assert text[k:k + len(old)] == old
        return text[:k] + rep + text[k + len(old):]
    return Site("%s.%s" % (kind, name), kind, path, ln + 1, func, src.split("\n")[ln].strip(), patch, note)


AV_FN = re.compile(r"^(\s*)(?:pub\s+)?fn\s+(?:\([^)]*\)\s*)?(\w+)")


def av_functions(lines):
    """Per line the Avant function it lies in, and each function's
    (first, last) line."""
    owner = [""] * len(lines)
    spans = {}
    k = 0
    while k < len(lines):
        mt = AV_FN.match(lines[k])
        if mt and lines[k].rstrip().endswith("{"):
            ind, name = mt.group(1), mt.group(2)
            j = k + 1
            while j < len(lines) and not (lines[j].startswith(ind + "}") and not lines[j].startswith(ind + " ")):
                j += 1
            for x in range(k, min(j + 1, len(lines))):
                if not owner[x] or len(ind) > 0:
                    owner[x] = name
            spans.setdefault(name, (k, j))
            k += 1
            continue
        k += 1
    return owner, spans


def curated_av(entry, kind):
    name, path, func, pat, new, note = entry
    src = read(os.path.join(WT, path))
    lines = src.split("\n")
    _, spans = av_functions(lines)
    if func not in spans:
        raise SystemExit("plant: %s.%s: no function %s in %s" % (kind, name, func, path))
    f0, f1 = spans[func]
    lo = sum(len(x) + 1 for x in lines[:f0])
    hi = sum(len(x) + 1 for x in lines[:f1 + 1])
    return find_in_body(kind, name, path, func, src, src, lo, hi, pat, new, note)


def mir_sites():
    """Each barrier statement compiler/mir/ lowers (b.barrier(...),
    b.barrier_at(...)), removed: the store it precedes has none."""
    sites = []
    d = os.path.join(WT, "compiler", "mir")
    for f in sorted(os.listdir(d)):
        if not f.endswith(".av") or f in MIR_SKIP:
            continue
        src = read(os.path.join(d, f))
        lines = src.split("\n")
        owner, _ = av_functions(lines)
        count = {}
        for k, ln in enumerate(lines):
            mt = re.match(r"^(\s*)b\.barrier(_at)?\(\w+(\.\w+)*\)\s*$", ln)
            if not mt:
                continue
            func = owner[k] or "top"
            n = count.get(func, 0)
            count[func] = n + 1

            def patch(text, k=k, ind=mt.group(1)):
                ls = text.split("\n")
                ls[k] = ind
                return "\n".join(ls)
            sites.append(Site(ident("emitter.%s.%s.%d" % (f[:-3], func, n)), "emitter", "compiler/mir/" + f, k + 1, func, ln.strip(), patch,
                              "the barrier statement the lowering puts before a reference store"))
    return sites


KINDS = ["barrier", "overwrite", "moved", "card", "root", "scope", "emitter", "atomic"]


def all_sites():
    sites = c_sites()
    sites += [curated_c(e, "card") for e in CARD]
    sites += [curated_av(e, "emitter") for e in EMIT]
    sites += [(curated_av if e[1].endswith(".av") else curated_c)(e, "atomic") for e in ATOMIC]
    sites += mir_sites()
    order = {k: i for i, k in enumerate(KINDS)}
    sites.sort(key=lambda s: (order[s.kind], s.file, s.line, s.id))
    ids = [s.id for s in sites]
    if len(ids) != len(set(ids)):
        raise SystemExit("plant: two sites share an id")
    return sites


def site_by_id(sid):
    for s in all_sites():
        if s.id == sid:
            return s
    raise SystemExit("plant: no site %s (sh tools/plant.sh list)" % sid)


# ---------------------------------------------------------------- places

def plant_dir():
    p = os.environ.get("PLANT_DIR")
    if not p:
        s = os.environ.get("SCRATCH")
        if not s:
            raise SystemExit("plant: set SCRATCH (the plants are built in $SCRATCH/plant) or PLANT_DIR; the tool never defaults to /tmp")
        p = os.path.join(s, "plant")
    p = os.path.abspath(p)
    if "=" in p:
        raise SystemExit("plant: %s holds '=', which breaks the build's prefix map" % p)
    return p


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for blk in iter(lambda: f.read(1 << 20), b""):
            h.update(blk)
    return h.hexdigest()


def sh(cmd, log, cwd=None, env=None, timeout=900):
    """Runs CMD (a list; the caller bounds it with timeout(1)) with stdin
    from /dev/null, its output and errors capped at 20 MB into LOG;
    returns (status, wall, cpu)."""
    t0 = time.time()
    r0 = resource.getrusage(resource.RUSAGE_CHILDREN)
    cap = 20000000
    kept = 0
    with open(log, "ab") as lf:
        p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, cwd=cwd, env=env)
        while True:
            blk = p.stdout.read(65536)
            if not blk:
                break
            if kept < cap:
                lf.write(blk[:cap - kept])
                kept += len(blk)
        p.wait()
    r1 = resource.getrusage(resource.RUSAGE_CHILDREN)
    cpu = (r1.ru_utime - r0.ru_utime) + (r1.ru_stime - r0.ru_stime)
    return p.returncode, time.time() - t0, cpu


# ---------------------------------------------------------------- prepare

WRAP_TOOLS = ["ld", "objcopy", "mv", "rm"]

LOGGER = r'''import json, os, shutil, sys
log, snap, build, name, cwd = sys.argv[1:6]
argv = sys.argv[6:]
with open(log, "a") as f:
    f.write(json.dumps({"tool": name, "cwd": cwd, "argv": argv}) + "\n")
if name == "rm":
    # What the build removes from build/ is kept: the merged units and
    # the merges' scripts, which a plant's rebuild reads.
    for a in argv:
        if a.startswith("-"):
            continue
        p = os.path.abspath(os.path.join(cwd, a))
        if not p.startswith(build + "/") or not os.path.lexists(p):
            continue
        d = os.path.join(snap, os.path.relpath(p, build))
        os.makedirs(os.path.dirname(d), exist_ok=True)
        if os.path.isdir(p):
            shutil.copytree(p, d, dirs_exist_ok=True)
        else:
            shutil.copy2(p, d)
'''


def prepare():
    P = plant_dir()
    os.makedirs(P, exist_ok=True)
    for need in ("runtime/build/avant_rt.o", "bin/avant-c-llvm", "bin/avant-b"):
        if not os.path.exists(os.path.join(WT, need)):
            raise SystemExit("plant: %s is missing in %s (sh tools/letters.sh)" % (need, WT))
    t0 = time.time()
    trace = os.path.join(P, "trace")
    if os.path.exists(trace):
        shutil.rmtree(trace)
    os.makedirs(trace)
    tr = os.path.join(trace, "runtime")
    shutil.copytree(os.path.join(WT, "runtime"), tr, symlinks=True, ignore=lambda d, names: ["build"] if d == os.path.join(WT, "runtime") else [])
    wrap = os.path.join(trace, "wrap")
    os.makedirs(wrap)
    snap = os.path.join(trace, "snap")
    os.makedirs(snap)
    log = os.path.join(trace, "commands.jsonl")
    logger = os.path.join(wrap, "logger.py")
    with open(logger, "w") as f:
        f.write(LOGGER)
    real_cc = subprocess.run(["sh", os.path.join(WT, "runtime/build.sh"), "--cc"], capture_output=True, text=True, stdin=subprocess.DEVNULL).stdout.strip()
    if not real_cc:
        raise SystemExit("plant: runtime/build.sh --cc named no compiler")
    real = {"cc": shutil.which(real_cc) or real_cc}
    for t in WRAP_TOOLS:
        real[t] = shutil.which(t)
    for t, r in real.items():
        w = os.path.join(wrap, t)
        with open(w, "w") as f:
            f.write('#!/bin/sh\npython3 -I %s %s %s %s %s "$PWD" "$@" || exit 1\nexec %s "$@"\n' % (
                shlex.quote(logger), shlex.quote(log), shlex.quote(snap), shlex.quote(os.path.join(tr, "build")), t, shlex.quote(r)))
        os.chmod(w, 0o755)
    env = dict(os.environ)
    env.update({"CC": os.path.join(wrap, "cc"), "PATH": wrap + ":" + env.get("PATH", ""),
                "LLVM_CONFIG": "/nonexistent/llvm-config", "BIND_LLVM_CONFIG": "/nonexistent/llvm-config",
                "AVANT_RUNTIME_BUILD_LOCK": "1"})
    blog = os.path.join(trace, "build.log")
    if os.path.exists(blog):
        os.unlink(blog)
    rc, wall, cpu = sh(["sh", os.path.join(tr, "build.sh")], blog, cwd=trace, env=env, timeout=600)
    if rc != 0:
        raise SystemExit("plant: the traced build failed (%s)" % blog)
    print("prepare: traced build of the runtime: %.1f s wall, %.1f s CPU (%s)" % (wall, cpu, blog))
    # The traced build makes the worktree's objects, byte for byte.
    wb = os.path.join(WT, "runtime", "build")
    tb = os.path.join(tr, "build")
    finals = sorted(f for f in os.listdir(wb) if f.endswith(".o") and f != "avant_llvm.o")
    diff = [f for f in finals if not os.path.exists(os.path.join(tb, f)) or sha(os.path.join(tb, f)) != sha(os.path.join(wb, f))]
    if diff:
        raise SystemExit("plant: the traced build's objects differ from the worktree's: %s (is runtime/build current?)" % " ".join(diff))
    print("prepare: the traced build's %d objects are the worktree's, byte for byte" % len(finals))
    # The base: the worktree's runtime with its build, lib and tests.
    base = os.path.join(P, "base")
    if os.path.exists(base):
        shutil.rmtree(base)
    os.makedirs(base)
    for d in ("runtime", "lib", "tests", "examples", "tools"):
        shutil.copytree(os.path.join(WT, d), os.path.join(base, d), symlinks=True,
                        ignore=lambda d, names: [n for n in names if n == ".build.lock"])
    shutil.copy2(os.path.join(WT, "avant.toml"), os.path.join(base, "avant.toml"))
    cache = os.path.join(P, "cache")
    if os.path.exists(cache):
        shutil.rmtree(cache)
    shutil.copytree(snap, cache)
    cmds = [json.loads(x) for x in open(log)]
    with open(os.path.join(P, "build.json"), "w") as f:
        json.dump({"trace_root": tr, "commands": cmds, "real": real, "finals": finals,
                   "sha": {f: sha(os.path.join(wb, f)) for f in finals}}, f)
    # Every unit's rebuild, unplanted, gives the base's bytes: the replay
    # is exact, so a plant that changes no byte is a noop and not a run.
    units = sorted(set(os.path.relpath(c, tr) for c in compiled_sources(cmds, tr)))
    bad = []
    tt = []
    for u in units:
        d = os.path.join(P, "selfcheck")
        if os.path.exists(d):
            shutil.rmtree(d)
        st = rebuild(d, u, None, quiet=True)
        tt.append(st["secs"])
        if st["status"] != "noop":
            bad.append("%s (%s)" % (u, st["status"]))
    shutil.rmtree(os.path.join(P, "selfcheck"), ignore_errors=True)
    if bad:
        raise SystemExit("plant: an unplanted rebuild differs from the base: %s" % ", ".join(bad))
    print("prepare: every unit's unplanted rebuild (%d units, %.1f s to %.1f s each) gives the base's bytes" % (len(units), min(tt), max(tt)))
    # The base compiler for the emitter's plants: B compiles the
    # unplanted compiler as the planted ones are compiled; it must be C'.
    bc = os.path.join(P, "basec")
    if os.path.exists(bc):
        shutil.rmtree(bc)
    st = build_compiler(bc, None)
    if st["status"] != "built":
        raise SystemExit("plant: the base compiler did not build (%s)" % st.get("log"))
    same = sha(os.path.join(bc, "bin", "avant")) == sha(os.path.join(WT, "bin", "avant-c-llvm"))
    with open(os.path.join(P, "basec.sha"), "w") as f:
        f.write(sha(os.path.join(bc, "bin", "avant")) + "\n")
    print("prepare: the base compiler built in %.1f s; %s" % (st["secs"], "it is C' byte for byte" if same else "it differs from C' (a plant compiler is compared with this one)"))
    print("prepare: done in %.0f s; PLANT_DIR=%s" % (time.time() - t0, P))


def compiled_sources(cmds, tr):
    out = []
    for c in cmds:
        if c["tool"] == "cc" and "-c" in c["argv"]:
            for a in c["argv"]:
                if a.endswith(".c") and a.startswith(tr + "/") and "/third_party/" not in a:
                    out.append(a)
    return out


# ---------------------------------------------------------------- the replay

OBJCOPY_VALUE = {"--rename-section", "-R", "-j", "-N", "-K", "-L", "-W", "-G", "--add-section", "--set-section-flags", "-I", "-O", "-B"}


def io_of(c):
    """(inputs, outputs, in_place) of one logged command."""
    t, a = c["tool"], c["argv"]
    cwd = c["cwd"]

    def ab(x):
        return os.path.normpath(os.path.join(cwd, x))
    if t == "cc":
        if "-c" not in a or "-o" not in a:
            return [], [], False
        out = ab(a[a.index("-o") + 1])
        ins = [ab(x) for x in a if x.endswith((".c", ".S")) and not x.startswith("-")]
        return ins, [out], False
    if t == "ld":
        out = None
        ins = []
        i = 0
        while i < len(a):
            x = a[i]
            if x == "-o":
                out = ab(a[i + 1])
                i += 2
                continue
            if x == "-T":
                ins.append(ab(a[i + 1]))
                i += 2
                continue
            if not x.startswith("-"):
                ins.append(ab(x))
            i += 1
        return ins, [out] if out else [], False
    if t == "objcopy":
        pos = []
        extra = []
        i = 0
        while i < len(a):
            x = a[i]
            if x in OBJCOPY_VALUE:
                i += 2
                continue
            if x.startswith("-"):
                if x.startswith("--keep-global-symbols="):
                    extra.append(ab(x[len("--keep-global-symbols="):]))
                i += 1
                continue
            pos.append(ab(x))
            i += 1
        if len(pos) == 1:
            return pos + extra, pos, True
        return pos[:1] + extra, pos[1:2], False
    if t == "mv":
        pos = [ab(x) for x in a if not x.startswith("-")]
        return pos[:1], pos[1:2], False
    return [], [], False


def rebuild(pdir, unit, patch, quiet=False):
    """Makes PDIR/runtime from the base (hard links), applies PATCH (a
    function of the source text, or None) to UNIT (a path under
    runtime/), and replays the logged commands that the unit feeds.
    Returns the status record (also written to PDIR/status.json)."""
    P = plant_dir()
    with open(os.path.join(P, "build.json")) as f:
        bj = json.load(f)
    tr = bj["trace_root"]
    t0 = time.time()
    if os.path.exists(pdir):
        shutil.rmtree(pdir)
    os.makedirs(pdir)
    base = os.path.join(P, "base")
    for d in ("runtime", "lib"):
        subprocess.run(["cp", "-al", os.path.join(base, d), os.path.join(pdir, d)], check=True, stdin=subprocess.DEVNULL)
    link_rest(base, pdir)
    rt = os.path.join(pdir, "runtime")
    bdir = os.path.join(rt, "build")
    src_path = os.path.join(rt, unit)
    status = {"unit": unit}
    if patch is not None:
        text = read(src_path)
        new = patch(text)
        write(src_path, new)
        if new == text:
            status.update({"status": "noop", "why": "the patch changed no source text", "secs": time.time() - t0})
            return finish(pdir, status, quiet)
    # The intermediates the build removed, as it read them.
    cache = os.path.join(P, "cache")
    linked = []
    for dp, dn, fn in os.walk(cache):
        for x in fn:
            s = os.path.join(dp, x)
            d = os.path.join(bdir, os.path.relpath(s, cache))
            if not os.path.lexists(d):
                os.makedirs(os.path.dirname(d), exist_ok=True)
                os.link(s, d)
                linked.append(d)

    def mp(x):
        return rt + x[len(tr):] if x == tr or x.startswith(tr + "/") else x
    dirty = {os.path.join(tr, unit)}
    written = set()
    blog = os.path.join(pdir, "build.log")
    ran = 0
    for c in bj["commands"]:
        ins, outs, inplace = io_of(c)
        if not outs or not any(i in dirty for i in ins):
            continue
        # The paths of the trace's tree become the plant's (the objects'
        # bytes do not depend on it: the build maps the tree's path away).
        argv = [mp(x) for x in c["argv"]]
        tool = c["tool"]
        exe = bj["real"][tool]
        for o in outs:
            po = mp(o)
            if inplace:
                if os.path.exists(po) and os.stat(po).st_nlink > 1:
                    shutil.copy2(po, po + ".plant-copy")
                    os.replace(po + ".plant-copy", po)
            elif os.path.lexists(po):
                os.unlink(po)
        with open(blog, "a") as lf:
            lf.write("+ %s %s\n" % (tool, " ".join(shlex.quote(x) for x in argv)))
        r = subprocess.run([exe] + argv, cwd=mp(c["cwd"]) if os.path.isdir(mp(c["cwd"])) else rt,
                           stdin=subprocess.DEVNULL, stdout=open(blog, "a"), stderr=subprocess.STDOUT)
        ran += 1
        if r.returncode != 0:
            status.update({"status": "build-failed", "why": "%s exited %d" % (tool, r.returncode), "secs": time.time() - t0, "log": blog})
            return finish(pdir, status, quiet)
        if tool == "mv":
            dirty.discard(ins[0])
        for o in outs:
            dirty.add(o)
            written.add(o)
    # The intermediates leave: the tree is the base's but for the plant.
    for d in linked:
        if os.path.lexists(d):
            os.unlink(d)
    for f in os.listdir(bdir):
        p = os.path.join(bdir, f)
        if f not in bj["finals"] and f not in os.listdir(os.path.join(base, "runtime", "build")):
            if os.path.isdir(p):
                shutil.rmtree(p)
            else:
                os.unlink(p)
    changed = []
    for f in bj["finals"]:
        tf = os.path.join(tr, "build", f)
        if tf in written:
            if sha(os.path.join(bdir, f)) != bj["sha"][f]:
                changed.append(f)
    if not written:
        status.update({"status": "build-failed", "why": "no command of the build reads %s" % unit, "secs": time.time() - t0})
        return finish(pdir, status, quiet)
    lc = subprocess.run(["sh", os.path.join(rt, "link-check.sh"), bdir, os.path.join(rt, "avant_rt.exports")],
                        stdin=subprocess.DEVNULL, stdout=open(blog, "a"), stderr=subprocess.STDOUT)
    if lc.returncode != 0:
        status.update({"status": "build-failed", "why": "link-check.sh failed", "secs": time.time() - t0, "log": blog})
        return finish(pdir, status, quiet)
    status.update({"status": "built" if changed else "noop", "commands": ran, "changed": changed,
                   "why": "" if changed else "the planted objects are the base's, byte for byte",
                   "secs": time.time() - t0})
    return finish(pdir, status, quiet)


def finish(pdir, status, quiet):
    with open(os.path.join(pdir, "status.json"), "w") as f:
        json.dump(status, f)
    if not quiet:
        print("build: %s %s in %.1f s%s" % (status["status"], status["unit"], status["secs"],
                                           (": " + status["why"]) if status.get("why") else (" (%s)" % ", ".join(status.get("changed", [])))))
    return status


def link_rest(base, pdir):
    """The rest of a test root: AVANT_ROOT is also where the test files
    find their fixtures, goldens and examples (avant_test_root), so the
    plant's tree names the base's (read only)."""
    for d in ("tests", "examples", "tools"):
        os.symlink(os.path.join(base, d), os.path.join(pdir, d))
    if not os.path.exists(os.path.join(pdir, "avant.toml")):
        os.symlink(os.path.join(base, "avant.toml"), os.path.join(pdir, "avant.toml"))


def build_compiler(pdir, site):
    """PDIR/bin/avant: B compiles the compiler of a copy of compiler/
    (planted at SITE when given), as tools/letters.sh builds C', against
    the base runtime (hard links). Status built, noop (the compiler is the
    base compiler's bytes) or build-failed."""
    P = plant_dir()
    t0 = time.time()
    if os.path.exists(pdir):
        shutil.rmtree(pdir)
    os.makedirs(os.path.join(pdir, "bin"))
    base = os.path.join(P, "base")
    for d in ("runtime", "lib"):
        subprocess.run(["cp", "-al", os.path.join(base, d), os.path.join(pdir, d)], check=True, stdin=subprocess.DEVNULL)
    link_rest(base, pdir)
    shutil.copytree(os.path.join(WT, "compiler"), os.path.join(pdir, "compiler"))
    status = {"unit": site.file if site else "compiler (unplanted)"}
    if site:
        path = os.path.join(pdir, site.file)
        text = read(path)
        new = site.patch(text)
        if new == text:
            status.update({"status": "noop", "why": "the patch changed no source text", "secs": time.time() - t0})
            return finish(pdir, status, True)
        write(path, new)
    env = {k: v for k, v in os.environ.items() if k not in ("AVANT_BACKEND", "AVANT_ROOT")}
    env["AVANT_VERIFY"] = "1"
    mold = shutil.which("mold")
    if mold:
        # The link letters.sh makes: mold reads the LLVM object faster.
        d = os.path.join(P, "ld")
        os.makedirs(d, exist_ok=True)
        if not os.path.lexists(os.path.join(d, "ld.mold")):
            os.symlink(mold, os.path.join(d, "ld.mold"))
        with open(os.path.join(d, "cc"), "w") as f:
            f.write('#!/bin/sh\nexec %s -B%s -fuse-ld=mold "$@"\n' % (os.environ.get("CC", "cc"), d))
        os.chmod(os.path.join(d, "cc"), 0o755)
        env["CC"] = os.path.join(d, "cc")
    env["TMPDIR"] = os.path.join(pdir, "tmp")
    os.makedirs(env["TMPDIR"], exist_ok=True)
    blog = os.path.join(pdir, "build.log")
    rc, wall, cpu = sh(["timeout", "-k", "10", "900", os.path.join(WT, "bin", "avant-b"), "compile", "compiler/main.av", "bin/avant",
                        "--debug", "--cpu=baseline", "runtime/build/avant_llvm.o"], blog, cwd=pdir, env=env, timeout=900)
    shutil.rmtree(env["TMPDIR"], ignore_errors=True)
    if rc != 0:
        status.update({"status": "build-failed", "why": "B exited %d" % rc, "secs": time.time() - t0, "log": blog})
        return finish(pdir, status, True)
    shutil.rmtree(os.path.join(pdir, "compiler"))
    status["secs"] = time.time() - t0
    status["cpu"] = cpu
    bs = os.path.join(P, "basec.sha")
    if site and os.path.exists(bs) and sha(os.path.join(pdir, "bin", "avant")) == open(bs).read().strip():
        status.update({"status": "noop", "why": "the planted compiler is the base compiler, byte for byte"})
    else:
        status.update({"status": "built", "changed": ["bin/avant"]})
    return finish(pdir, status, True)


def build(sid, show=True):
    s = site_by_id(sid)
    P = plant_dir()
    if not os.path.exists(os.path.join(P, "build.json")):
        raise SystemExit("plant: run sh tools/plant.sh prepare first")
    pdir = os.path.join(P, "p", s.id)
    noop = os.environ.get("PLANT_NOOP") == "1"
    if s.file.startswith("compiler/"):
        st = build_compiler(pdir, None if noop else s)
        if noop and st["status"] == "built":
            # the unplanted compiler, compared with the base compiler
            st["status"] = "noop" if sha(os.path.join(pdir, "bin", "avant")) == open(os.path.join(P, "basec.sha")).read().strip() else "built"
            finish(pdir, st, True)
    else:
        st = rebuild(pdir, s.file[len("runtime/"):], None if noop else s.patch, quiet=True)
        if noop and st["status"] == "built":
            pass
        if not noop and s.kind == "atomic" and st["status"] == "noop" and st.get("changed") == []:
            # A plain access can compile to the atomic one's bytes in the
            # default build (a relaxed load is a load on x86-64), but it
            # is still a data race, and the kind's detector builds the
            # runtime again under ThreadSanitizer from the planted source,
            # where the two differ: such a plant is run.
            st.update({"status": "built", "why": "the default objects are the base's; the ThreadSanitizer build is not"})
            finish(pdir, st, True)
    if show:
        print("build %s: %s in %.1f s%s" % (s.id, st["status"], st["secs"],
                                            (": " + st["why"]) if st.get("why") else " (%s)" % ", ".join(st.get("changed", []))))
    return s, st


# ---------------------------------------------------------------- detectors

GC_FILES = os.environ.get("PLANT_GC_FILES", "").split() or [
    "tests/cases/test_gc_runtime_stores.av", "tests/cases/test_gc.av", "tests/cases/test_heap.av",
    "tests/cases/test_gc_complete.av", "tests/cases/test_gc_behavior.av", "tests/cases/test_gc_checks.av",
    "tests/cases/test_gc_defrag.av", "tests/cases/test_gc_foundation.av", "tests/cases/test_gc_hints.av",
    "tests/cases/test_gc_pinned.av", "tests/cases/test_gc_sizing.av", "tests/cases/test_gc_tenured.av",
    "tests/cases/test_gc_typemaps.av", "tests/cases/test_gc_verify_incr.av", "tests/cases/test_hash_keyed.av",
    "tests/cases/test_safepoints.av", "tests/cases/test_tasks.av", "tests/cases/test_heap_waits.av"]
# age: the stress mode with every small object kept young (and moved at
# every collection) through its first PLANT_STRESS_AGE collections
# (default 16), so a handle a call lacks meets a moving object even when
# its argument was made many allocations before the call.
STRESS_AGE = os.environ.get("PLANT_STRESS_AGE", "16")
MODES_ALL = {"verify": "AVANT_GC_VERIFY=1", "stress": "AVANT_GC_STRESS=1", "plain": "",
             "young": "AVANT_YOUNG_MB=1", "nursery": "AVANT_NURSERY=0",
             "age": "AVANT_GC_STRESS=1 AVANT_GC_STRESS_AGE=" + STRESS_AGE}
MODES = [(m, MODES_ALL[m]) for m in os.environ.get("PLANT_MODES", "verify,stress,age,plain,young,nursery").split(",")]


def set_mode(env, var):
    """ENV with the variables of a mode (MODES_ALL's words) set."""
    for kv in var.split():
        k, v = kv.split("=", 1)
        env[k] = v


def suite_lim(var):
    """The suite's own file limit for a mode (tools/suite-limit.sh)."""
    return subprocess.run(["sh", os.path.join(WT, "tools", "suite-limit.sh")] + var.split()[:1], cwd=WT,
                          capture_output=True, text=True, stdin=subprocess.DEVNULL).stdout.strip() or "900"


def jobs():
    return os.environ.get("PLANT_JOBS") or os.environ.get("LEDGER_CPUS") or "2"


# A file's cut. The harness stops a test process whose tree used the cut's
# CPU seconds, that used no CPU and started or ended no process for its
# stall time (300 s, or the cut when less), or that ran four times the cut
# on the clock. A planted defect often makes a program spin, and a
# spinning file would hold the plant for the whole suite limit, so a
# plant's files are cut far below it; but a file slow by the machine's load
# alone meets such a cut too (the collector's slowest files under the
# stress mode take more than 300 CPU seconds at a load of 100), and a stop
# the load made is no verdict on the plant. So a stop is a kill only where
# it shows the plant made the file spin:
#   - the cut is the base's own: PLANT_CUT_TIMES (3) times the CPU seconds
#     the unplanted base's run of the same file in the same mode used in
#     this campaign (OUT/base/*-each.tsv, written by `run base OUT`; the
#     campaign runs it first), never below PLANT_CUT_FLOOR (60 s, so a file
#     of a few seconds is not cut by its compile's swing); a file stopped
#     for its CPU at that cut used three times what it uses without the
#     plant: a kill (`spun`).
#   - where that multiple is above the suite's own limit for the pass, the
#     cut is that limit; with no such measure (no base run in OUT, or the
#     base's file failed or was itself stopped) it is PLANT_FILE_LIMIT
#     (default 300 s; 0: the suite's limit). A stop by either is no verdict
#     (`cut`): the plant and the load cannot be told apart.
#   - a stop by the stall rule (`stall`) or by the clock (`wall`), and a
#     file whose run ended with no verdict line (`bound`: the tool's own
#     bound, the cut's four times and two minutes, stopped it), are no
#     verdict at any cut: no CPU used says the file waited, not spun, and
#     the clock is the load's.
# A file that failed a check (`red`) is a kill as before. A detector with a
# kill is red; one with none but a file without verdict is `timeout` (no
# verdict: the next run of the plant runs it again); green otherwise. Each
# file's row goes to OUT/ID/gc-files-each.tsv (own-tests: own-files-each.tsv):
# mode, file, outcome (ok, red, spun, cut, stall, wall, bound), wall
# seconds, CPU seconds (the file's processes, from the harness's usage
# line), the cut, the cut's rule (`base` or `fixed`), the harness's reason.
NO_VERDICT = ("cut", "stall", "wall", "bound")


def cut_times():
    return float(os.environ.get("PLANT_CUT_TIMES", "3"))


def cut_floor():
    return float(os.environ.get("PLANT_CUT_FLOOR", "60"))


def base_measures(out):
    """{(mode, file): CPU seconds} of the base's files that ended ok in
    the campaign of OUT (the plant's directory OUT/ID: its parent's base/),
    the last row of each."""
    got = {}
    bd = os.path.join(os.path.dirname(os.path.abspath(out)), "base")
    if os.path.abspath(out) == bd:
        return got
    for name in ("gc-files-each.tsv", "own-files-each.tsv"):
        p = os.path.join(bd, name)
        if not os.path.exists(p):
            continue
        for ln in open(p, errors="replace"):
            w = ln.rstrip("\n").split("\t")
            if len(w) >= 5 and w[2] == "ok" and w[4] not in ("", "-"):
                got[(w[0], w[1])] = float(w[4])
    return got


def file_cut(mode, f, lim, base):
    """(cut seconds, rule) for file F in MODE under the suite's limit LIM."""
    lim = int(lim)
    if (mode, f) in base:
        c = int(max(cut_floor(), cut_times() * base[(mode, f)]) + 0.999)
        if lim == 0 or c <= lim:
            return c, "base"
        # the multiple is past the suite's own limit: that limit, never
        # below what the base used, and a stop by it is no verdict
        return lim, "fixed"
    fixed = int(os.environ.get("PLANT_FILE_LIMIT", "300"))
    if fixed == 0 or (lim and fixed > lim):
        return lim, "fixed"
    return fixed, "fixed"


def file_outcome(status_line, rule):
    """A file's outcome from its harness verdict line (`ok tests/...` or
    `FAIL tests/...: why`; empty when none was written) and its cut's rule."""
    if not status_line:
        return "bound"
    if status_line.startswith("ok "):
        return "ok"
    why = status_line.split(": ", 1)[1] if ": " in status_line else ""
    if "(--file-limit)" in why or "times --file-limit" in why:
        if "of CPU time" in why:
            return "spun" if rule == "base" else "cut"
        if "did not move" in why:
            return "stall"
        return "wall"
    return "red"


def files_verdict(rows):
    """A detector's verdict from its files' rows (file, outcome, cut,
    rule, base CPU or None, reason): (verdict, note)."""
    kills, none = [], []
    for f, oc, cut, rule, bcpu, why in rows:
        b = os.path.basename(f)
        if oc == "red":
            kills.append(b)
        elif oc == "spun":
            kills.append("%s (spun: past %d CPU s, %g times the base's %.0f s)" % (b, cut, cut_times(), bcpu or 0))
        elif oc in NO_VERDICT:
            none.append("%s (%s: %s)" % (b, oc, why or "no verdict line within the bound"))
    if kills:
        return "red", " ".join(kills)
    if none:
        return "timeout", "no verdict: %s; %d files ok; run again" % ("; ".join(none), sum(1 for r in rows if r[1] == "ok"))
    return "green", ""


def run_files(compiler, files, mode, var, out, tag, j, root, eachname):
    """FILES (paths relative to the base) run from the base under the
    mode's variables VAR, J at a time, each by its own `COMPILER test` with
    its own cut; their logs one after another in OUT/TAG.log, their rows in
    OUT/EACHNAME. Returns (rows, wall, cpu) for files_verdict."""
    import concurrent.futures
    P = plant_dir()
    cwd = os.path.join(P, "base")
    lim = suite_lim(var)
    base = base_measures(out)
    if os.path.basename(os.path.abspath(out)) == "base":
        # the base measures every file: the suite's own limit, never a cut
        cuts = {f: (int(lim), "fixed") for f in files}
    else:
        cuts = {f: file_cut(mode, f, lim, base) for f in files}
    log = os.path.join(out, tag + ".log")
    tmp = os.path.join(out, "tmp-" + tag)
    parts = os.path.join(out, tag + ".parts")
    shutil.rmtree(parts, ignore_errors=True)
    os.makedirs(parts)

    def one(k, f):
        env = det_env(root, compiler, os.path.join(tmp, str(k)))
        set_mode(env, var)
        cut, rule = cuts[f]
        flog = os.path.join(parts, "%03d.log" % k)
        # the harness ends a file by four times its cut at the latest; this
        # bound is only against the harness itself hanging
        bound = 4 * cut + 120 if cut else 4 * 900 + 120
        t0 = time.time()
        sh(["timeout", "-k", "10", str(bound), compiler, "test", "--jobs", "1", "--file-limit", str(cut),
            "--junit", os.path.join(tmp, "%d.xml" % k), f], flog, cwd=cwd, env=env, timeout=bound)
        wall = time.time() - t0
        status, why, cpu = "", "", None
        for ln in open(flog, errors="replace"):
            if ln.startswith(("ok tests/", "FAIL tests/")):
                status = ln.rstrip("\n")
                if ln.startswith("FAIL") and ": " in status:
                    why = status.split(": ", 1)[1]
            m = re.match(r"cpu: .*?; user ([\d.]+) s, sys ([\d.]+) s", ln)
            if m:
                cpu = float(m.group(1)) + float(m.group(2))
        return (f, file_outcome(status, rule), cut, rule, base.get((mode, f)), why, wall, cpu)

    t0 = time.time()
    r0 = resource.getrusage(resource.RUSAGE_CHILDREN)
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, int(j))) as ex:
        res = list(ex.map(lambda kf: one(*kf), enumerate(files)))
    r1 = resource.getrusage(resource.RUSAGE_CHILDREN)
    with open(log, "ab") as lf:
        for k in range(len(files)):
            with open(os.path.join(parts, "%03d.log" % k), "rb") as pf:
                shutil.copyfileobj(pf, lf)
    shutil.rmtree(parts, ignore_errors=True)
    clean_tmp(tmp)
    with open(os.path.join(out, eachname), "a") as fo:
        for f, oc, cut, rule, bcpu, why, wall, cpu in res:
            fo.write("%s\t%s\t%s\t%.1f\t%s\t%d\t%s\t%s\n" % (mode, f, oc, wall, "-" if cpu is None else "%.1f" % cpu, cut, rule, why))
    rows = [r[:6] for r in res]
    return rows, time.time() - t0, (r1.ru_utime - r0.ru_utime) + (r1.ru_stime - r0.ru_stime)


def det_env(root, compiler, tmp):
    env = {k: v for k, v in os.environ.items() if k not in ("AVANT_BACKEND", "AVANT_COMPILER", "AVANT_GC_VERIFY", "AVANT_GC_STRESS", "AVANT_GC_STRESS_AGE", "AVANT_YOUNG_MB", "AVANT_NURSERY")}
    env["AVANT_ROOT"] = root
    env["TMPDIR"] = tmp
    os.makedirs(tmp, exist_ok=True)
    return env


# Units no matrix program reaches: a plant there skips the quick matrix.
MATRIX_SKIP = {"avant_http.c", "avant_json.c", "avant_os.c"}
QUICK_ONLY = ["*__old__young", "*__large__young", "*__pinned__young", "*__tenured__young", "*__survivor__old", "*__mature*", "calls_*", "xcalls_*", "handles_*", "tasks_*", "bufx_*", "big_*", "huge_*", "views_*", "*method*"]


def matrix_run(root, compiler, out, tag, modes, only):
    tool = os.path.join(WT, "tools", "heap-matrix.sh")
    if not os.path.exists(tool):
        return "skipped", "tools/heap-matrix.sh is not in this tree yet", 0, 0
    env = det_env(root, compiler, os.path.join(out, "tmp-" + tag))
    env["AVANT_COMPILER"] = compiler
    env["HEAP_MATRIX_JOBS"] = jobs()
    if os.environ.get("PLANT_ALL") != "1":
        # the first red run ends the matrix: a kill needs one
        env["HEAP_MATRIX_FIRST"] = "1"
    args = ["--modes", modes]
    for o in only:
        args += ["--only", o]
    log = os.path.join(out, tag + ".log")
    if os.path.exists(os.path.join(out, tag)):
        shutil.rmtree(os.path.join(out, tag))
    rc, wall, cpu = sh(["timeout", "-k", "10", "900", "sh", tool, "run", os.path.join(out, tag)] + args, log, cwd=WT, env=env)
    clean_tmp(os.path.join(out, "tmp-" + tag))
    reds = [ln[5:].strip() for ln in open(log, errors="replace") if ln.startswith("red: ")]
    note = ("%d red: " % len(reds) + "; ".join(reds[:4])) if reds else "status %d" % rc
    if rc == 124:
        # a hang: the time limit stopped it (caught, but say where)
        bd = os.path.join(out, tag, "bin")
        progs = sorted(os.listdir(bd), key=lambda f: os.path.getmtime(os.path.join(bd, f))) if os.path.isdir(bd) else []
        note = "hang: the 900 s limit stopped it in program %s; " % (progs[-1] if progs else "?") + note
    return ("green" if rc == 0 else "red"), note, wall, cpu


def detector_matrix(root, compiler, out):
    """The whole matrix in PLANT_MATRIX_MODES (default all five)."""
    return matrix_run(root, compiler, out, "matrix", os.environ.get("PLANT_MATRIX_MODES", "all"), [])


def detector_matrix_cf(root, compiler, out):
    """The whole matrix compiled with AVANT_LLVM_CALL_FORMS=1 (the barrier
    and the push as runtime calls, not the emitter's inline copies: the
    runtime's own fast paths, such as a push's slot barrier, run only so),
    --modes stress,verify,plain (PLANT_MATRIX_CF_MODES)."""
    os.environ["AVANT_LLVM_CALL_FORMS"] = "1"
    try:
        return matrix_run(root, compiler, out, "matrix-cf", os.environ.get("PLANT_MATRIX_CF_MODES", "stress,verify,plain"), [])
    finally:
        del os.environ["AVANT_LLVM_CALL_FORMS"]


def detector_mature_matrix(root, compiler, out):
    """The matrix's cells whose rounds run while the thread allocates in
    the mature space (states mature, mature_large), verify then stress."""
    if os.path.basename(OWN_UNIT[0]) in MATRIX_SKIP:
        return "skipped", "no matrix program reaches %s" % OWN_UNIT[0], 0, 0
    return matrix_run(root, compiler, out, "mature-matrix", "verify,stress", ["*__mature*"])


def detector_quick_matrix(root, compiler, out):
    """The matrix's cells that hold a young reference in an object that is
    not young (old, large, pinned, tenured holders) and an old one in a
    survivor, under the verifier (barriers, nearly free) then the stress
    mode (roots and scopes); skipped for a unit no matrix program reaches."""
    if os.path.basename(OWN_UNIT[0]) in MATRIX_SKIP:
        return "skipped", "no matrix program reaches %s" % OWN_UNIT[0], 0, 0
    # A lost handle shows only when its object moves, which the stress
    # mode forces at every allocation (and its age variant for every
    # object made in the last collections); the verifier adds nothing there.
    modes = "stress,age" if OWN_KIND[0] in ("root", "scope") else "verify,stress"
    return matrix_run(root, compiler, out, "quick-matrix", modes, QUICK_ONLY)


def clean_tmp(t):
    shutil.rmtree(t, ignore_errors=True)


def gc_mode(name):
    """The detector of one mode's pass over the collector's test files
    (gc-verify, gc-stress, gc-plain, gc-young, gc-nursery): a red pass
    (any file failing) is a kill."""
    var = MODES_ALL[name]

    def det(root, compiler, out):
        # Only the files the base has: a base prepared before a file was
        # added would fail the run on the missing path, a red that is no
        # kill.
        cwd = os.path.join(plant_dir(), "base")
        files = [f for f in GC_FILES if os.path.exists(os.path.join(cwd, f))]
        rows, wall, cpu = run_files(compiler, files, name, var, out, "gc-" + name, jobs(), root, "gc-files-each.tsv")
        v, note = files_verdict(rows)
        return v, note, wall, cpu
    return det


def detector_gen(root, compiler, out):
    kinds = os.environ.get("PLANT_GEN_KINDS")
    if kinds and OWN_KIND[0] not in kinds.split(","):
        return "skipped", "gen runs for %s plants only here (PLANT_GEN_KINDS)" % kinds, 0, 0
    env = det_env(root, compiler, os.path.join(out, "tmp-gen"))
    env["GEN_COMPILER"] = compiler
    env["GEN_REDUCE"] = "0"
    env["GEN_JOBS"] = jobs()
    n = os.environ.get("PLANT_GEN_N", "100")
    seed = os.environ.get("PLANT_GEN_SEED", "5000")
    rc, wall, cpu = sh(["timeout", "-k", "10", "900", "sh", os.path.join(WT, "tools", "gen-diff.sh"), n, seed, os.path.join(out, "gen")],
                       os.path.join(out, "gen.log"), cwd=WT, env=env)
    clean_tmp(os.path.join(out, "tmp-gen"))
    note = ""
    try:
        bad = [ln.rstrip("\n").split("\t") for ln in open(os.path.join(out, "gen", "results.tsv"))]
        bad = [b for b in bad if len(b) > 2 and not b[0].startswith("#") and b[2] != "agree"]
        note = "%d programs: " % len(bad) + " ".join(b[1] + ":" + b[2] for b in bad[:8])
    except OSError:
        pass
    return ("green" if rc == 0 else "red"), note if rc else "status 0", wall, cpu


# tsan: ThreadSanitizer over the suite's threaded files (tools/san-suite.sh's
# thread mode, its build and suite steps) with the plant's runtime
# instrumented, in a copy of the plant's runtime sources (the instrumented
# build writes runtime/build/san/thread/, which must not reach the base
# through the plant tree's hard links); a plant of the compiler's own code
# runs with the programs' code instrumented too (SAN_SUITE_CODE=1). Red when
# a step's programs misbehave or any report is left (the suppressions are
# tests/san/tsan.supp's); the base has none. Run for the atomic kind only
# (PLANT_TSAN_KINDS, a comma list, for others): no other kind's plant is a
# race.
def detector_tsan(root, compiler, out):
    kinds = os.environ.get("PLANT_TSAN_KINDS", "atomic").split(",")
    if OWN_KIND[0] not in kinds and OWN_KIND[0] != "base":
        return "skipped", "tsan runs for the %s kinds only (PLANT_TSAN_KINDS)" % ",".join(kinds), 0, 0
    t = os.path.join(out, "tsan-root")
    if os.path.exists(t):
        shutil.rmtree(t)
    os.makedirs(os.path.join(t, "bin"))
    shutil.copytree(os.path.join(root, "runtime"), os.path.join(t, "runtime"), symlinks=True,
                    ignore=lambda d, names: ["build"] if d == os.path.join(root, "runtime") else [])
    base = os.path.join(plant_dir(), "base")
    for d in ("lib", "tests", "examples", "tools"):
        os.symlink(os.path.join(root if d == "lib" else base, d), os.path.join(t, d))
    os.symlink(os.path.join(base, "avant.toml"), os.path.join(t, "avant.toml"))
    os.symlink(compiler, os.path.join(t, "bin", "avant-c-llvm"))
    env = det_env(t, compiler, os.path.join(out, "tmp-tsan"))
    env["SAN_SUITE_JOBS"] = jobs()
    env["SAN_SUITE_RUNNER"] = ""
    if OWN_FILE[0].startswith("compiler/") or os.environ.get("PLANT_TSAN_CODE") == "1":
        env["SAN_SUITE_CODE"] = "1"
    so = os.path.join(out, "tsan")
    if os.path.exists(so):
        shutil.rmtree(so)
    os.makedirs(os.path.join(so, "reports"))
    tool = os.path.join(t, "tools", "san-suite.sh")
    log = os.path.join(out, "tsan.log")
    wall = cpu = 0.0
    note = ""
    for step in ("build", "suite"):
        rc, w, c = sh(["timeout", "-k", "10", "900", "sh", tool, "--step", step, so, "thread"], log, cwd=t, env=env)
        wall += w
        cpu += c
        if rc != 0:
            note = "the %s step failed (status %d)" % (step, rc)
            break
    reps = []
    rd = os.path.join(so, "reports")
    for dp, _, fn in os.walk(rd):
        for x in fn:
            with open(os.path.join(dp, x), errors="replace") as f:
                for ln in f:
                    if ln.startswith("WARNING: ThreadSanitizer"):
                        reps.append(ln.strip()[len("WARNING: ThreadSanitizer: "):])
    if reps:
        note = ("%d reports: " % len(reps)) + "; ".join(sorted(set(reps))[:4]) + ((" (" + note + ")") if note else "")
    clean_tmp(os.path.join(out, "tmp-tsan"))
    shutil.rmtree(os.path.join(t, "runtime"), ignore_errors=True)
    return ("red" if (reps or note) else "green"), note or "0 reports", wall, cpu


# own-tests: the suite's files that exercise the planted site's own unit
# (a collector unit's plant and an emitter plant take the collector's and
# the closures' files).
OWN = {
    "avant_http.c": "test_std_http test_std_http_safety test_http_seam",
    "avant_zlib.c": "test_std_zlib",
    "avant_base64.c": "test_std_base64 test_base64_paths",
    "avant_json.c": "test_std_json test_json_decode test_heap_waits",
    "avant_str.c": "test_strings test_stdlib test_types_and_text",
    "avant_buf.c": "test_stdlib test_strings test_heap_waits",
    "avant_io.c": "test_io test_system",
    "avant_sys.c": "test_system",
    "avant_os.c": "test_system",
    "avant_task.c": "test_tasks test_threads test_task_results",
    "avant_hash.c": "test_hash_keyed test_hash_slice_key test_hash_walks",
    "avant_array.c": "test_verbs test_walks",
    "emitter": "test_gc test_safepoints test_closures",
}
OWN_MODES = os.environ.get("PLANT_OWN_MODES", "stress,age,verify,plain").split(",")


def own_files(unit):
    key = "emitter" if unit.startswith(("compiler/", "runtime/avant_gc_")) else os.path.basename(unit)
    names = OWN.get(key, "").split()
    # the files the base has (its tests run from there)
    return [f for f in ("tests/cases/%s.av" % n for n in names) if os.path.exists(os.path.join(plant_dir(), "base", f))]


def detector_own(root, compiler, out):
    """The planted unit's own test files under AVANT_GC_STRESS=1, then
    AVANT_GC_VERIFY=1, then plain; the first red pass kills (a file that
    opens ports runs alone: one job for avant_http.c)."""
    unit = OWN_UNIT[0]
    files = own_files(unit)
    if not files:
        return "skipped", "no own test files for %s" % unit, 0, 0
    tw = tc = 0.0
    for name in OWN_MODES:
        j = "1" if unit.endswith("avant_http.c") else jobs()
        rows, wall, cpu = run_files(compiler, files, name, MODES_ALL[name], out, "own-" + name, j, root, "own-files-each.tsv")
        tw += wall
        tc += cpu
        v, note = files_verdict(rows)
        if v != "green":
            return v, "%s: %s" % (name, note), tw, tc
    return "green", "", tw, tc


OWN_UNIT = ["-"]
OWN_FILE = ["-"]
OWN_KIND = ["-"]

DETECTORS = {"tsan": detector_tsan, "matrix": detector_matrix, "matrix-cf": detector_matrix_cf, "mature-matrix": detector_mature_matrix, "quick-matrix": detector_quick_matrix, "gen": detector_gen, "own-tests": detector_own}
for _m in MODES_ALL:
    DETECTORS["gc-" + _m] = gc_mode(_m)


def expand(dets):
    """A detector list with gc-files as its modes' passes (PLANT_MODES)."""
    out = []
    for d in dets:
        if d == "gc-files":
            out += ["gc-" + m for m, _ in MODES]
        elif d in DETECTORS:
            out.append(d)
        else:
            raise SystemExit("plant: no detector %s (quick-matrix, matrix, matrix-cf, gc-files or gc-MODE, gen, own-tests, tsan)" % d)
    return out


def full_dets():
    return expand(os.environ.get("PLANT_DETECTORS", "quick-matrix,own-tests,gen").split(","))


# The quick detectors: a plant's first runner call (with PLANT_ONE_STEP=1)
# runs its build and the detectors of the full list up to the first one not
# in PLANT_QUICK, each a few minutes at most; every later detector (the
# whole matrix, its call forms, one mode's pass over the collector's files,
# the differential: up to about ten minutes each) is a runner call of its
# own, made only while the plant survives. One call holding the lock for a
# survivor's whole second tier (20 to 30 minutes) kept a whole-machine
# request waiting that long.
QUICK = set(os.environ.get("PLANT_QUICK", "tsan,quick-matrix,mature-matrix,own-tests").split(","))


def split_dets():
    """(the first call's detectors, the later ones, one call each)."""
    dets = full_dets()
    k = 0
    while k < len(dets) and dets[k] in QUICK:
        k += 1
    return dets[:k], dets[k:]


def verdicts_of(d):
    rows = []
    p = os.path.join(d, "verdicts.tsv")
    if os.path.exists(p):
        rows = [ln.rstrip("\n").split("\t") for ln in open(p)]
    return rows


def run(sid, out, dets):
    """Runs the detectors DETS on plant SID that OUT/SID has no verdict of
    yet, stopping at a red one unless PLANT_ALL=1; when the plant is then
    killed, or every detector of the full list (PLANT_DETECTORS) has a
    verdict, its line goes to OUT/results.tsv and its tree is removed."""
    out = os.path.abspath(out)
    os.makedirs(out, exist_ok=True)
    P = plant_dir()
    pdir = os.path.join(P, "p", sid)
    st_path = os.path.join(pdir, "status.json")
    d = os.path.join(out, sid)
    if sid == "base":
        # The unplanted base, through the same detectors: each must be
        # green here, or it tells no plant from the base.
        pdir = os.path.join(P, "base")
        s = Site("base", "base", "-", 0, "-", "", None)
        st = {"status": "built", "secs": 0.0, "unit": "-"}
    else:
        s = site_by_id(sid)
        if os.path.exists(st_path) and os.environ.get("PLANT_REBUILD") != "1":
            st = json.load(open(st_path))
        else:
            if os.path.exists(d):
                shutil.rmtree(d)  # verdicts of an earlier build
            _, st = build(sid)
    os.makedirs(d, exist_ok=True)
    json.dump(st, open(os.path.join(d, "build.json"), "w"))
    site = "%s:%d" % (s.file, s.line)
    rp = os.path.join(out, "results.tsv")
    if st["status"] != "built":
        # A plant that changed nothing (or did not build) is never run:
        # no detector can count it as a kill.
        line = "%s\t%s\t%s\t%s\t%.0f\t\n" % (sid, s.kind, site, st["status"], st["secs"])
        open(rp, "a").write(line)
        print(line, end="")
        return
    compiler = os.path.join(pdir, "bin", "avant") if s.file.startswith("compiler/") else os.path.join(WT, "bin", "avant-c-llvm")
    OWN_FILE[0] = s.file
    OWN_UNIT[0] = s.file if sid != "base" else os.environ.get("PLANT_BASE_UNIT", "-")
    OWN_KIND[0] = s.kind
    every = os.environ.get("PLANT_ALL") == "1"
    for name in dets:
        rows = verdicts_of(d)
        # A detector's verdict stands; its time-out is none (run again).
        if any(r[0] == name and r[1] != "timeout" for r in rows):
            continue
        if not every and any(r[1] == "red" for r in rows):
            break
        v, note, wall, cpu = DETECTORS[name](pdir, compiler, d)
        with open(os.path.join(d, "verdicts.tsv"), "a") as f:
            f.write("%s\t%s\t%.1f\t%.1f\t%s\n" % (name, v, wall, cpu, note))
        print("%s %s: %s in %.0f s (%.0f CPU s) %s" % (sid, name, v, wall, cpu, note if v != "green" else ""))
        if v == "red" and not every:
            break
    rows = verdicts_of(d)
    # The last row of each detector is its verdict (a time-out may be
    # followed by a run that gave one).
    last = {}
    for r in rows:
        last[r[0]] = r
    rows = list(last.values())
    have = {r[0] for r in rows}
    reds = [r[0] for r in rows if r[1] == "red"]
    touts = [r[0] for r in rows if r[1] == "timeout"]
    if (reds and not every) or all(x in have for x in full_dets()):
        res = ("killed-by=" + reds[0]) if reds else ("timed-out=" + ",".join(touts)) if touts else "survived"
        secs = st["secs"] + sum(float(r[2]) for r in rows)
        line = "%s\t%s\t%s\t%s\t%.0f\t%s\n" % (sid, s.kind, site, res, secs, " ".join("%s=%s(%.0fs)" % (r[0], r[1], float(r[2])) for r in rows))
        if not os.path.exists(rp) or not any(ln.split("\t")[0] == sid for ln in open(rp)):
            open(rp, "a").write(line)
        print(line, end="")
        if os.environ.get("PLANT_KEEP") != "1" and sid != "base":
            shutil.rmtree(pdir, ignore_errors=True)


def campaign(out, kinds):
    """Every site of KINDS without a line in OUT/results.tsv, PLANT_PAR at
    a time; each plant's build and each detector its own runner command."""
    out = os.path.abspath(out)
    os.makedirs(out, exist_ok=True)
    sites = [s for s in all_sites() if not kinds or s.kind in kinds]
    if os.environ.get("PLANT_IDS"):
        want = os.environ["PLANT_IDS"].split()
        by = {s.id: s for s in sites}
        sites = [by[w] for w in want if w in by]
    rp = os.path.join(out, "results.tsv")
    done = {ln.split("\t")[0] for ln in open(rp)} if os.path.exists(rp) else set()
    runner = shlex.split(os.environ.get("PLANT_RUNNER", ""))
    par = int(os.environ.get("PLANT_PAR", "2"))
    todo = [s for s in sites if s.id not in done]
    me = [sys.executable, "-I", os.path.abspath(__file__)]
    lg = os.path.join(out, "campaign.log")

    def chain(sid):
        # one plant: its build, then each detector, each a runner call
        steps = [["build", sid]] + [["run", sid, out, x] for x in full_dets()]
        if os.environ.get("PLANT_ONE_STEP") == "1":
            # the plant's build and its quick detectors in one runner call
            # (one wait for the lock and the CPUs, when a plant takes
            # minutes), then each later detector a call of its own
            first, later = split_dets()
            steps = ([["run", sid, out, ",".join(first)]] if first else [["build", sid]]) + [["run", sid, out, x] for x in later]
        for st in steps:
            if st[0] == "run":
                rows = verdicts_of(os.path.join(out, sid))
                if os.path.exists(rp) and any(ln.split("\t")[0] == sid for ln in open(rp)):
                    return
            words = [w.replace("{id}", sid).replace("{step}", st[0] if len(st) < 4 else st[3]) for w in runner]
            with open(lg, "a") as f:
                subprocess.run(words + me + st, stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT)
    # The base's measures first: each pass over the collector's files in the
    # list run once on the unplanted base in this OUT, each a runner call;
    # its files' CPU seconds set the plants' cuts (run_files).
    have = {r[0] for r in verdicts_of(os.path.join(out, "base"))}
    for x in full_dets():
        if x.startswith("gc-") and x not in have and todo:
            words = [w.replace("{id}", "base").replace("{step}", x) for w in runner]
            with open(lg, "a") as f:
                subprocess.run(words + me + ["run", "base", out, x], stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT)
    import threading
    sem = threading.Semaphore(par)
    threads = []
    deadline = os.environ.get("PLANT_DEADLINE")  # HH:MM today: no plant starts after it
    batch = int(os.environ.get("PLANT_BATCH", "1")) if os.environ.get("PLANT_ONE_STEP") == "1" else 1
    groups = [todo[i:i + batch] for i in range(0, len(todo), batch)]

    def chain_many(ids):
        # several plants, each built and run through its quick detectors,
        # in one runner call: one wait for the lock and the CPUs for
        # minutes of work; then each survivor's later detectors, each a
        # call of its own
        first, later = split_dets()
        words = [w.replace("{id}", ids[0] + ("+%d" % (len(ids) - 1) if len(ids) > 1 else "")).replace("{step}", "run") for w in runner]
        with open(lg, "a") as f:
            subprocess.run(words + me + ["runmany", out, "--dets", ",".join(first)] + ids, stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT)
        for sid in ids:
            for x in later:
                if os.path.exists(rp) and any(ln.split("\t")[0] == sid for ln in open(rp)):
                    break
                words = [w.replace("{id}", sid).replace("{step}", x) for w in runner]
                with open(lg, "a") as f:
                    subprocess.run(words + me + ["run", sid, out, x], stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT)
    for g in groups:
        sem.acquire()
        if deadline and time.strftime("%H:%M") >= deadline:
            sem.release()
            with open(lg, "a") as f:
                f.write("campaign: PLANT_DEADLINE %s passed; not started: %s\n" % (deadline, " ".join(x.id for x in todo[todo.index(g[0]):])))
            break

        def go(g=g):
            try:
                if len(g) == 1:
                    chain(g[0].id)
                else:
                    chain_many([x.id for x in g])
            finally:
                sem.release()
        t = threading.Thread(target=go)
        t.start()
        threads.append(t)
    for t in threads:
        t.join()
    totals(out)


def totals(out):
    rows = [ln.rstrip("\n").split("\t") for ln in open(os.path.join(out, "results.tsv"))]
    n = len(rows)
    c = {}
    for r in rows:
        c[r[3]] = c.get(r[3], 0) + 1
    killed = sum(v for k, v in c.items() if k.startswith("killed-by="))
    touts = sum(v for k, v in c.items() if k.startswith("timed-out="))
    print("plants %d: noop %d, build-failed %d, killed %d (%s), survived %d, no verdict (a detector timed out) %d" % (
        n, c.get("noop", 0), c.get("build-failed", 0), killed,
        ", ".join("%s %d" % (k[len("killed-by="):], v) for k, v in sorted(c.items()) if k.startswith("killed-by=")),
        c.get("survived", 0), touts))


def reread(d):
    """The passes over test files of plant directory D (OUT/ID: its
    gc-MODE.log and own-MODE.log) read again by files_verdict's rule,
    against OUT/base's measures; D is only read. A stop's cut is read from
    its harness line: a CPU stop is the plant's (`spun`) only at the cut
    the base's measure gives. A file another gc pass of the plant read and
    this one has no verdict line for was ended by the run's bound: no
    verdict."""
    d = os.path.abspath(d)
    base = base_measures(d)
    old = {}
    for r in verdicts_of(d):
        old[r[0]] = r[1]
    names = sorted(n for n in os.listdir(d) if re.match(r"(gc|own)-\w+\.log$", n))
    gc_seen = set()
    for n in names:
        if n.startswith("gc-"):
            gc_seen |= {ln.split()[1].rstrip(":") for ln in open(os.path.join(d, n), errors="replace") if ln.startswith(("ok tests/", "FAIL tests/"))}
    for n in names:
        tag = n[:-4]
        mode = tag.split("-", 1)[1]
        if mode not in MODES_ALL:
            continue
        lim = suite_lim(MODES_ALL[mode])
        rows = []
        for ln in open(os.path.join(d, n), errors="replace"):
            if not ln.startswith(("ok tests/", "FAIL tests/")):
                continue
            line = ln.rstrip("\n")
            f = line.split()[1].rstrip(":")
            why = line.split(": ", 1)[1] if line.startswith("FAIL") and ": " in line else ""
            m = re.search(r"used (\d+) s of CPU time", why)
            cut, rule = (int(m.group(1)), "fixed") if m else (0, "fixed")
            bc, br = file_cut(mode, f, lim, base)
            if m and br == "base" and bc == cut:
                rule = "base"
            rows.append((f, file_outcome(line, rule), cut, rule, base.get((mode, f)), why))
        if tag.startswith("gc-"):
            # a file another pass of this plant ran and this one has no
            # verdict line for: the run's bound ended it (`bound`)
            seen = {r[0] for r in rows}
            for f in sorted(gc_seen - seen):
                rows.append((f, "bound", 0, "fixed", base.get((mode, f)), ""))
        v, note = files_verdict(rows)
        det = ("gc-" + mode) if tag.startswith("gc-") else "own-tests (%s)" % mode
        was = old.get("gc-" + mode) if tag.startswith("gc-") else old.get("own-tests")
        print("%s %s: %s%s (%d files read; base measures: %d; recorded: %s)" % (
            os.path.basename(d), det, v, (": " + note) if note else "", len(rows), len(base), was or "-"))


# ---------------------------------------------------------------- main

def main(argv):
    if not argv:
        raise SystemExit("usage: sh tools/plant.sh list|prepare|build ID|run ID OUT [DETECTORS]|campaign OUT [KIND...]|reread OUT/ID...")
    cmd = argv[0]
    if cmd == "list":
        sites = all_sites()
        kinds = argv[1:]
        for s in sites:
            if kinds and s.kind not in kinds:
                continue
            print("%s %s %s:%d %s :: %s" % (s.id, s.kind, s.file, s.line, s.func, s.text))
        cnt = {}
        for s in sites:
            cnt[s.kind] = cnt.get(s.kind, 0) + 1
        print("# %d sites: %s" % (len(sites), ", ".join("%s %d" % (k, cnt.get(k, 0)) for k in KINDS)), file=sys.stderr)
    elif cmd == "prepare":
        prepare()
    elif cmd == "build" and len(argv) == 2:
        build(argv[1])
    elif cmd == "run" and len(argv) in (3, 4):
        dets = expand(argv[3].split(",")) if len(argv) == 4 else full_dets()
        run(argv[1], argv[2], dets)
    elif cmd == "campaign" and len(argv) >= 2:
        for k in argv[2:]:
            if k not in KINDS:
                raise SystemExit("plant: no kind %s (%s)" % (k, ", ".join(KINDS)))
        campaign(argv[1], argv[2:])
    elif cmd == "runmany" and len(argv) >= 3:
        dets, ids = full_dets(), argv[2:]
        if len(ids) >= 2 and ids[0] == "--dets":
            dets, ids = (expand(ids[1].split(",")) if ids[1] else []), ids[2:]
        for sid in ids:
            try:
                if dets:
                    run(sid, argv[1], dets)
                else:
                    build(sid)
            except Exception as e:  # one plant's failure is its own line, not the batch's
                print("plant: %s: %s" % (sid, e))
    elif cmd == "reread" and len(argv) >= 2:
        for d in argv[1:]:
            reread(d)
    elif cmd == "totals" and len(argv) == 2:
        totals(argv[1])
    else:
        raise SystemExit("usage: sh tools/plant.sh list|prepare|build ID|run ID OUT [DETECTORS]|campaign OUT [KIND...]|reread OUT/ID...")


if __name__ == "__main__":
    main(sys.argv[1:])
