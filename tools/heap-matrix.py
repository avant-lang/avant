#!/usr/bin/env python3
"""The heap-state matrix's generator. A cell is (a primitive that stores,
moves or removes a reference) x (the state the container is in when it does)
x (the age of the stored element); each primitive is one Avant program,
tests/fixtures/heap/matrix/KIND_PRIM.av, and each cell one run of it,
`PROGRAM STATE AGE`, a process of its own (one compile serves the fourteen
cells of a primitive).

    python3 tools/heap-matrix.py --write   regenerate tests/fixtures/heap/matrix/
    python3 tools/heap-matrix.py --check   status 1 when a fixture differs from
                                           what the generator writes (or one is
                                           missing or left over)
    python3 tools/heap-matrix.py --list    one line per cell: NAME KIND PRIM STATE AGE
                                           (NAME is KIND_PRIM__STATE__AGE)
    python3 tools/heap-matrix.py --na      the cells left out, with the reason
    python3 tools/heap-matrix.py --stderr-ok  PROGRAM<TAB>PREFIX: the stderr lines a
                                           primitive's program writes by design
    python3 tools/heap-matrix.py --atomic  the threaded cells' programs (atomic_*.av,
                                           below the kinds), one a line
    python3 tools/heap-matrix.py --waits   the lock-wait cells' programs (waits_*.av), one a line
    python3 tools/heap-matrix.py run OUT [--modes M,M|all] [--only GLOB]...
                                           compile every program and run every
                                           cell (or those whose name matches a
                                           GLOB) in
                                           each mode (default verify,stress;
                                           all: plain, verify, stress, age, young,
                                           nursery); tools/heap-matrix.sh is
                                           this command

The primitives are the runtime's stores and moves of a reference word (the
stores tools/gc-lint.sh lists; the moves inside a buffer: reverse, the sorts,
insert, delete_at, concat, a hash's growth and compaction) and the stores
generated code writes (an element, a field, a struct copy, a union, an
optional, a closure's capture, a task's capture, a channel's send), each on
the container kinds it applies to. The states:

    young     just made, no collection since
    survivor  one young collection since: young, survived, copied into a
              survivor block (it moved)
    aged      a young collection where nearly everything survived aged its
              dense block where it lies: young, survived, not moved
    old       two complete collections since: not young, not large
    large     a large object (its buffer past the large-object size) made old
    pinned    pinned while young, then stored into and collected
    tenured   made while the collector retires whole young budgets (a build
              where nearly everything survives): promoted where it lies with
              no trace, never a survivor
    mature    young, and the rounds of the primitive run while the thread
              allocates in the mature space (avant_alloc_in_mature, which
              user C may call): a buffer the primitive allocates (a growth,
              a dup, a slice, a split) and its elements are born old while
              the container's elements are young
    mature_large  the same with a large (2,000-element) container

and the element is young (made just before the store, held by nothing else
afterwards) or old (made first and made old by two complete collections).

Each program checks that its container reached the state, where the collector
mode lets that state arise (the default mode and AVANT_GC_VERIFY=1: not under
AVANT_GC_STRESS=1, which collects before every allocation, AVANT_YOUNG_MB,
whose fixed budget never ages or retires, or AVANT_NURSERY=0, where nothing
is young; there the same code runs with shorter building loops, the state
being one the mode never makes). It then runs eight rounds of the primitive,
a young collection after the first, collections with garbage between, and
checks every value of the container against a model kept in numbers (an
Array(Int) or a Hash(Int, Int), which hold no references), twice. It prints
"ok", or "bad N" and the state it missed. tools/heap-matrix.sh compiles and
runs the cells under the collector modes; tests/cases/test_heap_matrix.av
runs them in the suite.
"""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
OUT = os.path.join(ROOT, "tests", "fixtures", "heap", "matrix")

STATES = ["young", "survivor", "aged", "old", "large", "pinned", "tenured", "mature", "mature_large"]
AGES = ["young", "old"]

STATE_DESC = {
    "young": "just made, with no collection since",
    "survivor": "young after one young collection, copied into a survivor block",
    "aged": "young, aged in place in a dense block by a young collection where nearly everything survived",
    "old": "made old by two complete collections",
    "large": "a large object made old",
    "pinned": "pinned while young, then stored into and collected",
    "tenured": "made while the collector retires whole young budgets, then promoted where it lies with no trace",
    "mature": "young, with the primitive run while the thread allocates in the mature space (avant_alloc_in_mature, user C's switch): what the primitive allocates is born old",
    "mature_large": "the same with a large container",
}
AGE_DESC = {
    "young": "young (made just before the store, held by nothing else after it)",
    "old": "old (made first and made old by two complete collections)",
}

HEADER = """// Generated by tools/heap-matrix.py: change the generator, then run
// `python3 tools/heap-matrix.py --write`.
//
// The heap-state matrix's primitive {name}: {pdesc}.
// Run as `PROGRAM STATE AGE`, one cell: STATE is the container's state
// when the primitive runs (young, survivor, aged, old, large, pinned,
// tenured, mature, mature_large: the generator says what each is), AGE the stored element's
// (young: made just before the store and held by nothing else after it;
// old: made first and made old by two complete collections). The program
// puts the container in its state (checked through
// tests/fixtures/heap/matrix/matrix.c where the collector mode makes that
// state), runs eight rounds of the primitive with collections between, and
// checks every value against a model kept in numbers. It prints "ok".
"""

COMMON = """
class Node {
  next: Node?
}

class Box {
  c: CT

  fn initialize(c: CT) {
    self.c = c
  }
}

lib mx {
  fun mx_flags(b: Box, w: Int): Int
  fun mx_addr(b: Box, w: Int): Int
  fun mx_pin(b: Box, w: Int)
  fun mx_unpin
  fun avant_alloc_in_mature(on: Int32)
  fun avant_gc_collect
  fun avant_gc_collect_young
}

// The object of the container the state is about (matrix.c's path).
fn target: Int {
  TARGET
}

fn v(code: Int): String {
  "v${code}"
}

// The old elements: made first, made old by two complete collections.
fn old_pool: Array(String) {
  xs: Array(String) = []
  for i in 0..64 {
    xs.push(v(900000 + i))
  }
  xs
}

// Round R's element (young when Y): its code, and the element itself.
fn ecode(r: Int, y: Bool): Int {
  if y {
    return 500000 + r
  }
  900000 + r % 64
}

fn elem(code: Int, olds: Array(String)): String {
  if code >= 900000 {
    return olds[code - 900000]
  }
  v(code)
}

// Whether the collector mode makes the states this program asks for.
fn strict: Bool {
  if _ = process.env("AVANT_GC_STRESS") {
    return false
  }
  if _ = process.env("AVANT_YOUNG_MB") {
    return false
  }
  if n = process.env("AVANT_NURSERY") {
    if n == "0" {
      return false
    }
  }
  true
}

// Under AVANT_GC_STRESS=1 every allocation is a collection already, so
// the garbage that makes collections in the other modes is a fortieth as
// long there: still hundreds of collections between a store and its
// check, at a fortieth of the time (the stress runs were nine tenths of
// the matrix's time).
fn stressed: Bool {
  if v = process.env("AVANT_GC_STRESS") {
    return v.size > 0
  }
  false
}

fn scaled(n: Int): Int {
  if stressed() {
    return n / 40 + 1
  }
  n
}

fn junk(n: Int): Int {
  t = 0
  for i in 0..scaled(n) {
    x = Node.new()
    if _ = x.next {
      t += 2
    } else {
      t += 1
    }
  }
  t
}

fn settle {
  mx.avant_gc_collect()
  mx.avant_gc_collect()
}

// Collections with garbage between: young ones and a complete one.
fn shake: Int {
  t = junk(20000)
  mx.avant_gc_collect_young()
  t += junk(20000)
  mx.avant_gc_collect_young()
  t += junk(5000)
  mx.avant_gc_collect()
  t += junk(20000)
  mx.avant_gc_collect_young()
  t
}

// The last element of a buffer of ES-byte elements that starts in the
// 256-byte card of its first element: the next one starts in the next
// card (cards are counted from the heap's start, which is card-aligned).
fn edge(b: Box, es: Int): Int {
  room = 256 - mx.mx_addr(b, target()) % 256
  k = (room + es - 1) / es - 1
  if k < 0 {
    return 0
  }
  k
}

fn miss(what: String, b: Box) {
  puts("state not reached: ${what} (flags ${mx.mx_flags(b, target())})")
}
"""

# How each state is reached: the body of `fn reach_STATE(st: Bool): Box`,
# which returns the box with its container in the state (N is the
# container's size).
REACH = {
    "young": """  b = make(N)
  if st && mx.mx_flags(b, target()) & 32 == 0 {
    miss("young", b)
  }
  b
""",
    "survivor": """  b = make(N)
  a = mx.mx_addr(b, target())
  mx.avant_gc_collect_young()
  if st && (mx.mx_flags(b, target()) & 40 != 40 || mx.mx_addr(b, target()) == a) {
    miss("survivor", b)
  }
  b
""",
    "aged": """  keep: Array(Node) = []
  for i in 0..4096 {
    keep.push(Node.new())
  }
  b = make(N)
  a = mx.mx_addr(b, target())
  lim = scaled(20000)
  if st {
    lim = 2000000
  }
  done = false
  i = 0
  while i < lim && !done {
    keep.push(Node.new())
    if i % 256 == 0 {
      f = mx.mx_flags(b, target())
      if f & 40 == 40 && mx.mx_addr(b, target()) == a {
        done = true
      } else if f & 32 == 0 {
        i = lim
      }
    }
    i += 1
  }
  if st && !done {
    miss("aged", b)
  }
  if keep.size == 0 {
    puts("never")
  }
  b
""",
    "old": """  b = make(N)
  settle()
  f = mx.mx_flags(b, target())
  if st && (f & 32 != 0 || f & 64 != 0) {
    miss("old", b)
  }
  b
""",
    "large": """  b = make(N)
  settle()
  f = mx.mx_flags(b, target())
  if st && (f & 32 != 0 || f & 64 == 0) {
    miss("large", b)
  }
  b
""",
    "pinned": """  b = make(N)
  mx.mx_pin(b, target())
  if st && mx.mx_flags(b, target()) & 33 != 33 {
    miss("pinned", b)
  }
  b
""",
    "mature": """  b = make(N)
  if st && mx.mx_flags(b, target()) & 32 == 0 {
    miss("young", b)
  }
  b
""",
    "mature_large": """  b = make(N)
  if st && mx.mx_flags(b, target()) & 96 != 96 {
    miss("young and large", b)
  }
  b
""",
    "tenured": """  head = Node.new()
  lim = scaled(20000)
  from = scaled(10000)
  if st {
    lim = 6000000
    from = 600000
  }
  t: Box? = nil
  a = 0
  done = false
  i = 0
  while i < lim && !done {
    x = Node.new()
    x.next = head
    head = x
    if i % 1024 == 0 {
      if tt = t {
        f = mx.mx_flags(tt, target())
        if f & 8 != 0 || mx.mx_addr(tt, target()) != a {
          t = nil
        } else if f & 32 == 0 {
          done = true
        }
      } else if i >= from {
        nt = make(N)
        a = mx.mx_addr(nt, target())
        t = nt
      }
    }
    i += 1
  }
  if _ = head.next {
  } else {
    puts("never")
  }
  if tt = t {
    if st && !done {
      miss("tenured", tt)
    }
    return tt
  }
  b = make(N)
  if st {
    miss("tenured", b)
  }
  b
""",
}

MAIN = """
fn reach(state: String, st: Bool): Box {
DISPATCH}

// The container's size: past the large-object size for the large state.
fn size_of(state: String): Int {
  if state == "large" || state == "mature_large" {
    return 2000
  }
  16
}

// The entry point is `fn run`: the run goldens build every fixture with
// `fn main` alone, and a cell needs its C half and its two arguments, so
// these programs are left to the matrix's own runs.
fn run {
  args = process.args()
  if args.size != 3 || (args[2] != "young" && args[2] != "old") {
    puts("usage: PROGRAM STATE AGE (AGE young or old)")
    return
  }
  state = args[1]
  y = args[2] == "young"
  olds = old_pool()
  settle()
  st = strict()
  // Garbage first, so the container is made in a fresh block after a
  // collection where little survived (a recycled block's hole promotes
  // in place; a dense block ages only after such a collection).
  pre = 20000
  if state == "aged" {
    pre = 400000
  }
  pt = junk(pre)
  m = model0(size_of(state))
  b = reach(state, st)
  bad = 0
  mature = state == "mature" || state == "mature_large"
  if mature {
    mx.avant_alloc_in_mature(1)
  }
  for r in 0..8 {
    op(b, m, r, olds, y)
    if r == 0 {
      mx.avant_gc_collect_young()
    }
  }
  if mature {
    mx.avant_alloc_in_mature(0)
  }
  t = shake()
  bad += check(b, m)
  if state == "pinned" {
    mx.mx_unpin()
  }
  t += shake()
  bad += check(b, m)
  if bad == 0 && t > 0 && pt > 0 {
    puts("ok")
  } else {
    puts("bad ${bad}")
  }
}
"""

# ---------------------------------------------------------------------------
# Container kinds. Each has the container type CT, the model type, the
# functions make(n), model0(n) and check(b, m), the default target path, and
# its primitives: name -> (description, op body, options). An op body is the
# body of `fn op(b: Box, m: MODEL, r: Int, olds: Array(String))`; `c` is
# round r's element code there (`c = ecode(r)` comes first).

ENTRY = """
struct Entry {
  name: String
  n: Int

  // A store through the receiver, which is the element itself where the
  // struct lies in a buffer or a field (the generated code's barrier on
  // an address, not on a holder it knows).
  fn rename(s: String, k: Int) {
    self.n = k
    self.name = s
  }
}
"""

ARR_MAKE = """fn make(n: Int): Box {
  xs: Array(String) = []
RESERVE  for i in 0..n {
    xs.push(v(i))
  }
  Box.new(xs)
}

fn model0(n: Int): Array(Int) {
  m: Array(Int) = []
  for i in 0..n {
    m.push(i)
  }
  m
}

fn check(b: Box, m: Array(Int)): Int {
  xs = b.c
  bad = 0
  if xs.size != m.size {
    bad += 1000
  }
  for i in 0..xs.size {
    if i < m.size && xs[i] != v(m[i]) {
      bad += 1
    }
  }
  bad
}
"""

ENT_MAKE = """fn make(n: Int): Box {
  xs: Array(Entry) = []
RESERVE  for i in 0..n {
    xs.push(Entry { name: v(i), n: i })
  }
  Box.new(xs)
}

fn model0(n: Int): Array(Int) {
  m: Array(Int) = []
  for i in 0..n {
    m.push(i)
  }
  m
}

fn check(b: Box, m: Array(Int)): Int {
  xs = b.c
  bad = 0
  if xs.size != m.size {
    bad += 1000
  }
  for i in 0..xs.size {
    if i < m.size && (xs[i].name != v(m[i]) || xs[i].n != m[i]) {
      bad += 1
    }
  }
  bad
}
"""

# A union element: an even initial position holds an Int; the model's
# negative code -(k + 1) stands for the Int k.
UNI_MAKE = """fn make(n: Int): Box {
  xs: Array(String | Int) = []
  for i in 0..n {
    if i % 2 == 0 {
      xs.push(i)
    } else {
      xs.push(v(i))
    }
  }
  Box.new(xs)
}

fn model0(n: Int): Array(Int) {
  m: Array(Int) = []
  for i in 0..n {
    if i % 2 == 0 {
      m.push(-(i + 1))
    } else {
      m.push(i)
    }
  }
  m
}

fn good(x: String | Int, want: Int): Bool {
  switch x {
    case s: String { want >= 0 && s == v(want) }
    case k: Int { want < 0 && k == -want - 1 }
  }
}

fn check(b: Box, m: Array(Int)): Int {
  xs = b.c
  bad = 0
  if xs.size != m.size {
    bad += 1000
  }
  for i in 0..xs.size {
    if i < m.size && !good(xs[i], m[i]) {
      bad += 1
    }
  }
  bad
}
"""

def hash_kind(ct, key_of, put, get_ok, walk_ok, extra=""):
    """A hash kind: KEY_OF(code) builds a key, PUT(key, code) the value
    stored, GET_OK the test of a looked-up value against the model's
    code, WALK_OK the test of a walked (key, value) pair."""
    return f"""{extra}fn key(k: Int): {key_of[0]} {{
  {key_of[1]}
}}

fn make(n: Int): Box {{
  h = {ct}.new()
  for i in 0..n {{
    h[key(i)] = {put.replace('CODE', '100000 + i').replace('ELEM', 'v(100000 + i)')}
  }}
  Box.new(h)
}}

fn model0(n: Int): Hash(Int, Int) {{
  m = Hash(Int, Int).new()
  for i in 0..n {{
    m[i] = 100000 + i
  }}
  m
}}

fn check(b: Box, m: Hash(Int, Int)): Int {{
  bad = 0
  if b.c.size != m.size {{
    bad += 1000
  }}
  for k, want in m {{
    if got = b.c[key(k)] {{
      if !({get_ok}) {{
        bad += 1
      }}
    }} else {{
      bad += 1
    }}
  }}
  for hk, hv in b.c {{
    {walk_ok}
  }}
  bad
}}
"""

HSS_MAKE = hash_kind(
    "Hash(String, String)", ("String", "v(k)"), "ELEM",
    "got == v(want)",
    """k = hk[1..].to_i() ?? -1
    if want = m[k] {
      if hv != v(want) {
        bad += 1
      }
    } else {
      bad += 1
    }""")
HIS_MAKE = hash_kind(
    "Hash(Int, String)", ("Int", "k"), "ELEM",
    "got == v(want)",
    """if want = m[hk] {
      if hv != v(want) {
        bad += 1
      }
    } else {
      bad += 1
    }""")
HXS_MAKE = hash_kind(
    "Hash(Key, String)", ("Key", "Key { s: v(k), i: k }"), "ELEM",
    "got == v(want)",
    """if want = m[hk.i] {
      if hv != v(want) || hk.s != v(hk.i) {
        bad += 1
      }
    } else {
      bad += 1
    }""",
    extra="""struct Key {
  s: String
  i: Int
}

""")
HSE_MAKE = hash_kind(
    "Hash(String, Entry)", ("String", "v(k)"), "Entry { name: ELEM, n: CODE }",
    "got.name == v(want) && got.n == want",
    """k = hk[1..].to_i() ?? -1
    if want = m[k] {
      if hv.name != v(want) || hv.n != want {
        bad += 1
      }
    } else {
      bad += 1
    }""")

HUK_MAKE = hash_kind(
    "Hash(UKey, String)", ("UKey", "UKey { s: v(k), i: k }"), "ELEM",
    "got == v(want)",
    """if want = m[hk.i] {
      if hv != v(want) || hk.s != v(hk.i) {
        bad += 1
      }
    } else {
      bad += 1
    }""",
    extra="""// A key with its own equality and hash (the table calls them).
struct UKey {
  s: String
  i: Int

  fn equals(other: UKey): Bool {
    self.i == other.i
  }

  fn hash(h: Hasher) {
    h.add(self.i)
  }
}

""")

# The fresh arrays the runtime fills: split and fields of a text of the
# container's size replace the container.
FRESH_MAKE = """fn text(n: Int, sep: String): String {
  t = Buf.new()
  for i in 0..n {
    if i > 0 {
      t.push_str(sep)
    }
    t.push_str(v(i))
  }
  t.to_s()
}

fn make(n: Int): Box {
  Box.new(text(n, ",").split(","))
}

fn model0(n: Int): Array(Int) {
  m: Array(Int) = []
  for i in 0..n {
    m.push(i)
  }
  m
}

fn check(b: Box, m: Array(Int)): Int {
  xs = b.c
  bad = 0
  if xs.size != m.size {
    bad += 1000
  }
  for i in 0..xs.size {
    if i < m.size && xs[i] != v(m[i]) {
      bad += 1
    }
  }
  bad
}
"""

# String keys counted: the key is the element; the model maps the key's
# code to its count.
HSI_MAKE = """fn make(n: Int): Box {
  h = Hash(String, Int).new()
  for i in 0..n {
    h[v(i)] = 1
  }
  Box.new(h)
}

fn model0(n: Int): Hash(Int, Int) {
  m = Hash(Int, Int).new()
  for i in 0..n {
    m[i] = 1
  }
  m
}

fn check(b: Box, m: Hash(Int, Int)): Int {
  bad = 0
  if b.c.size != m.size {
    bad += 1000
  }
  for k, want in m {
    if (b.c[v(k)] ?? -1) != want {
      bad += 1
    }
  }
  for hk, hv in b.c {
    k = hk[1..].to_i() ?? -1
    if (m[k] ?? -1) != hv {
      bad += 1
    }
  }
  bad
}
"""

SET_MAKE = """fn make(n: Int): Box {
  s = Set(String).new()
  for i in 0..n {
    s.add(v(i))
  }
  Box.new(s)
}

fn model0(n: Int): Hash(Int, Int) {
  m = Hash(Int, Int).new()
  for i in 0..n {
    m[i] = 1
  }
  m
}

fn check(b: Box, m: Hash(Int, Int)): Int {
  bad = 0
  if b.c.size != m.size {
    bad += 1000
  }
  for k, one in m {
    if !b.c.has(v(k)) {
      bad += one
    }
  }
  for x in b.c {
    k = x[1..].to_i() ?? -1
    if !m.has(k) {
      bad += 1
    }
  }
  bad
}
"""

HOLD_DECL = ENTRY + """
class Holder {
  s: String
  en: Entry
  u: String | Int
  o: String?
  f: (fn(): String)?
  xs: Array(String)

  fn initialize(n: Int) {
    self.s = v(n)
    self.en = Entry { name: v(n), n: n }
    self.u = v(n)
    self.o = v(n)
    self.f = capture(v(n))
    self.xs = [v(n)]
  }
}

fn capture(s: String): fn(): String {
  () { s }
}
"""

def hold_make(read):
    return f"""fn make(n: Int): Box {{
  Box.new(Holder.new(n))
}}

fn model0(n: Int): Array(Int) {{
  [n]
}}

fn check(b: Box, m: Array(Int)): Int {{
  h = b.c
  want = m[0]
  bad = 0
  {read}
  bad
}}
"""

BUF_MAKE = """fn make(n: Int): Box {
  bu = Buf.new()
  for i in 0..n {
    bu.push_str(v(i))
    bu.push_byte(44)
  }
  Box.new(bu)
}

fn model0(n: Int): Array(Int) {
  m: Array(Int) = []
  for i in 0..n {
    m.push(i)
  }
  m
}

fn check(b: Box, m: Array(Int)): Int {
  parts = b.c.to_s().split(",")
  bad = 0
  if parts.size != m.size + 1 {
    bad += 1000
  }
  for i in 0..m.size {
    if i < parts.size && parts[i] != v(m[i]) {
      bad += 1
    }
  }
  bad
}
"""

MUTEX_MAKE = """fn make(n: Int): Box {
  xs: Array(String) = []
  for i in 0..n {
    xs.push(v(i))
  }
  Box.new(sync.Mutex(Array(String)).new(xs))
}

fn model0(n: Int): Array(Int) {
  m: Array(Int) = []
  for i in 0..n {
    m.push(i)
  }
  m
}

fn check(b: Box, m: Array(Int)): Int {
  b.c.with((xs): Int {
    bad = 0
    if xs.size != m.size {
      bad += 1000
    }
    for i in 0..xs.size {
      if i < m.size && xs[i] != v(m[i]) {
        bad += 1
      }
    }
    bad
  })
}
"""

# The channel's values are received and sent back in order by the check.
CHAN_MAKE = """fn make(n: Int): Box {
  ch = sync.Channel(String).new(n + 64)
  for i in 0..n {
    if !ch.send(v(i)) {
      puts("never")
    }
  }
  Box.new(ch)
}

fn model0(n: Int): Array(Int) {
  m: Array(Int) = []
  for i in 0..n {
    m.push(i)
  }
  m
}

fn check(b: Box, m: Array(Int)): Int {
  got: Array(String) = []
  for i in 0..m.size {
    if s = b.c.recv() {
      got.push(s)
    }
  }
  bad = 0
  if got.size != m.size {
    bad += 1000
  }
  for i in 0..got.size {
    if got[i] != v(m[i]) {
      bad += 1
    }
    if !b.c.send(got[i]) {
      bad += 1
    }
  }
  bad
}
"""

VIEWS_MAKE = """// A long element (past the size from which a slice is a view of its
// base, not a copy), and the same with one byte more: element K is
// wide(K), and the model's -(K + 1) stands for long_of(K), the view of
// wide(K) without its last byte.
fn long_of(k: Int): String {
  "v${k}-xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
}

fn wide(k: Int): String {
  "${long_of(k)}z"
}

fn make(n: Int): Box {
  xs: Array(String) = []
  for i in 0..n {
    xs.push(wide(i))
  }
  Box.new(xs)
}

fn model0(n: Int): Array(Int) {
  m: Array(Int) = []
  for i in 0..n {
    m.push(i)
  }
  m
}

fn check(b: Box, m: Array(Int)): Int {
  xs = b.c
  bad = 0
  if xs.size != m.size {
    bad += 1000
  }
  for i in 0..xs.size {
    if i < m.size {
      if m[i] >= 0 && xs[i] != wide(m[i]) {
        bad += 1
      }
      if m[i] < 0 && xs[i] != long_of(-m[i] - 1) {
        bad += 1
      }
    }
  }
  bad
}
"""

CHR_MAKE = """// The container is the chars of a text of N letters; the model holds
// each letter's byte.
fn letters(n: Int): String {
  t = Buf.new()
  for i in 0..n {
    t.push_byte(97 + i % 26)
  }
  t.to_s()
}

fn make(n: Int): Box {
  Box.new(letters(n).chars())
}

fn model0(n: Int): Array(Int) {
  m: Array(Int) = []
  for i in 0..n {
    m.push(97 + i % 26)
  }
  m
}

fn check(b: Box, m: Array(Int)): Int {
  xs = b.c
  bad = 0
  if xs.size != m.size {
    bad += 1000
  }
  for i in 0..xs.size {
    if i < m.size && (xs[i].size != 1 || xs[i][0] != m[i]) {
      bad += 1
    }
  }
  bad
}
"""

CALLS_MAKE = """// The runtime's calls that take a String or a Buf and allocate while they
// hold it: each round pushes the result of a round trip of a long young
// String (made in the call, held by nothing else), each argument made
// just before the call (under the stress mode an object two allocations
// old is old and never moves again), so a reference the call keeps in C
// without its handle reads a moved or freed copy under the stress mode.
fn lv(k: Int): String {
  "v${k}-round-trip-padding-padding-padding-padding-padding-padding-padding-padding"
}

fn make(n: Int): Box {
  xs: Array(String) = []
  for i in 0..n {
    xs.push(lv(i))
  }
  Box.new(xs)
}

fn model0(n: Int): Array(Int) {
  m: Array(Int) = []
  for i in 0..n {
    m.push(i)
  }
  m
}

fn check(b: Box, m: Array(Int)): Int {
  xs = b.c
  bad = 0
  if xs.size != m.size {
    bad += 1000
  }
  for i in 0..xs.size {
    if i < m.size && xs[i] != lv(m[i]) {
      bad += 1
    }
  }
  bad
}

fn keep(b: Box, m: Array(Int), c: Int, got: String) {
  b.c.push(got)
  m.push(c)
}
"""

XCALLS_DECL = """// The runtime's exported calls a program reaches only through a lib
// declaration of its own (no library or lowering calls them), and
// libc's strchr, whose result points inside the String it was given.
lib rtb {
  fun avant_buf_set_ident(b: Buf, n: Int)
  fun avant_buf_set_size(b: Buf, n: Int)
  fun avant_buf_fill_appends(b: Buf, d: Array(Int), s: Array(Int), l: Array(Int), e: Array(Int), n: Int)
  fun avant_buf_copy_ranges(dst: Buf, src: Buf, d: Array(Int), s: Array(Int), l: Array(Int), n: Int)
  fun avant_fs_copy(src: String, dst: String): Int
}

lib cstr {
  fun strchr(s: String, c: Int32): String
  fun getpid: Int32
}

fn ints2(a: Int, b: Int): Array(Int) {
  xs: Array(Int) = [a, b]
  xs
}

// One fill_appends of two entries on a Buf with no storage: entry 0
// writes byte 33 at 0 (its growth collects), entry 1 byte 34 at 1, its
// numbers read from the arrays after the growth. W names the argument
// made again just before the call (0 the Buf, 1 to 4 the arrays).
fn fill_one(w: Int): String {
  g = Buf.new()
  d = ints2(0, 1)
  s = ints2(0, 0)
  l = ints2(0, 0)
  x = ints2(33, 34)
  if w == 0 {
    g = Buf.new()
  } else if w == 1 {
    d = ints2(0, 1)
  } else if w == 2 {
    s = ints2(0, 0)
  } else if w == 3 {
    l = ints2(0, 0)
  } else {
    x = ints2(33, 34)
  }
  rtb.avant_buf_fill_appends(g, d, s, l, x, 2)
  rtb.avant_buf_set_size(g, 2)
  g.to_s()
}

// One copy_ranges of two one-byte ranges from "ab" into a Buf with no
// storage: range 0's growth collects, range 1 is read from the arrays
// and the source after it. W names the argument made again just before
// the call (0 the destination, 1 the source, 2 to 4 the arrays).
fn copy_one(w: Int): String {
  g = Buf.new()
  f = "ab".bytes.to_buf()
  d = ints2(0, 1)
  s = ints2(0, 1)
  l = ints2(1, 1)
  if w == 0 {
    g = Buf.new()
  } else if w == 1 {
    f = "ab".bytes.to_buf()
  } else if w == 2 {
    d = ints2(0, 1)
  } else if w == 3 {
    s = ints2(0, 1)
  } else {
    l = ints2(1, 1)
  }
  rtb.avant_buf_copy_ranges(g, f, d, s, l, 2)
  rtb.avant_buf_set_size(g, 2)
  g.to_s()
}

"""


HANDLES_DECL = """
struct Entry {
  name: String
  n: Int
}

struct Key {
  s: String
  i: Int
}

// A key with its own equality and hash. A hot key's hash makes a young
// collection, so the runtime call that hashes it may move a hash made
// just before the call; the table never stores a hot key.
struct CKey {
  s: String
  i: Int
  hot: Bool

  fn equals(other: CKey): Bool {
    self.i == other.i
  }

  fn hash(h: Hasher) {
    if self.hot {
      mx.avant_gc_collect_young()
    }
    h.add(self.i)
  }
}

// The region in which nothing collects (the runtime's entries for user
// C): an object made and filled inside it is still young, with no
// collection since its birth, when the region ends, so the call that
// follows is the first to move it.
lib rgn {
  fun avant_gc_defer_enter
  fun avant_gc_defer_leave
}

"""

TASKS_DECL = """
// N small dead objects, a fixed count in every mode: what is made after
// them lies in another block than what was made before.
fn pad(n: Int): Int {
  t = 0
  for i in 0..n {
    x = Node.new()
    if _ = x.next {
      t += 2
    } else {
      t += 1
    }
  }
  t
}

fn pick(xs: Array(Int), i: Int): Int {
  xs[i]
}

// A joined task's trap: its text and site, as the join reports them.
fn trap_of(t: JoinHandle(Int)): String {
  v = t.join() else e {
    return "${e.what}|${e.site}"
  }
  "value ${v}"
}

// The value a task gives through RES, or "bad" when it gives none
// within about a second.
fn await_one(res: sync.Mutex(Array(String))): String {
  for i in 0..500 {
    n = res.with((rs): Int {
      rs.size
    })
    if n > 0 {
      return res.with((rs): String {
        rs[0]
      })
    }
    time.sleep_ms(2)
  }
  "bad"
}

// The watchdog of a round whose task may be left waiting on a gate for
// good: unless the round tells FIN it is done within a few seconds, the
// program stops (status 3) instead of hanging.
fn watch(fin: sync.Mutex(Array(Int))): JoinHandle(Int) {
  spawn {
    n = 0
    i = 0
    while n == 0 && i < 1500 {
      n = fin.with((d): Int {
        d.size
      })
      if n == 0 {
        time.sleep_ms(2)
      }
      i += 1
    }
    if n == 0 {
      puts("bad: a task waiting on a gate never went on")
      exit(3)
    }
    n
  }
}
"""

FILL_CK = "  for i in 0..4 {\n    h[CKey { s: \"k${c + i}\", i: c + i, hot: false }] = lv(c + i)\n  }\n"

# Long young Strings (large objects of their own, past the size from
# which a buffer of scalars is one): the model's -(K + 1) stands for
# big(K); the container's other elements are v(K).
BIG_MAKE = """fn pad(n: Int): String {
  "x".repeat(n)
}

fn big(k: Int): String {
  "${v(k)}-${pad(7000)}"
}

// The young big element joins the container by a concat of a fresh
// array, in a function of its own, so that no slot of the caller names
// it or the array afterwards: only the container's buffer does.
fn add_big(xs: Array(String), k: Int) {
  zs: Array(String) = [big(k)]
  xs.concat(zs)
}

fn make(n: Int): Box {
  xs: Array(String) = []
  for i in 0..n {
    xs.push(v(i))
  }
  Box.new(xs)
}

fn model0(n: Int): Array(Int) {
  m: Array(Int) = []
  for i in 0..n {
    m.push(i)
  }
  m
}

fn want(k: Int): String {
  if k < 0 {
    return big(-k - 1)
  }
  v(k)
}

fn check(b: Box, m: Array(Int)): Int {
  xs = b.c
  bad = 0
  if xs.size != m.size {
    bad += 1000
  }
  for i in 0..xs.size {
    if i < m.size && xs[i] != want(m[i]) {
      bad += 1
    }
  }
  bad
}
"""

# A young String of 1 MiB and more (a buffer a full collection the
# growth trigger runs leaves young, remembering its holders): the
# model's -(K + 1) stands for huge(K). mx_fulls (matrix.c) counts the
# complete collections.
HUGE_MAKE = """lib mxk {
  fun mx_fulls: Int
}

fn hpad: String {
  "h".repeat(1100000)
}

fn huge(k: Int): String {
  "${v(k)}-${hpad()}"
}

// The huge element stored into element J in a function of its own, so
// that no slot of the caller names it afterwards: only the container's
// buffer does.
fn put_huge(b: Box, j: Int, k: Int) {
  b.c[j] = huge(k)
}

// Allocation in the mature space until a complete collection runs: the
// collection the growth trigger asks for (no explicit one), which
// leaves a young buffer of 1 MiB or more young.
fn full_by_growth {
  f = mxk.mx_fulls()
  mx.avant_alloc_in_mature(1)
  i = 0
  while i < 64 && mxk.mx_fulls() == f {
    _ = junk(20000)
    i += 1
  }
  mx.avant_alloc_in_mature(0)
}

fn mature_run: Bool {
  args = process.args()
  args.size > 1 && (args[1] == "mature" || args[1] == "mature_large")
}

fn make(n: Int): Box {
  xs: Array(String) = []
  for i in 0..n {
    xs.push(v(i))
  }
  Box.new(xs)
}

fn model0(n: Int): Array(Int) {
  m: Array(Int) = []
  for i in 0..n {
    m.push(i)
  }
  m
}

fn check(b: Box, m: Array(Int)): Int {
  xs = b.c
  bad = 0
  if xs.size != m.size {
    bad += 1000
  }
  for i in 0..xs.size {
    if i < m.size {
      if m[i] >= 0 && xs[i] != v(m[i]) {
        bad += 1
      }
      if m[i] < 0 && (xs[i].size != 1100000 + v(-m[i] - 1).size + 1 || !xs[i].starts_with("${v(-m[i] - 1)}-hh")) {
        bad += 1
      }
    }
  }
  bad
}
"""

# A directory listing (the runtime fills a fresh array: its buffer, then
# each name) of a directory whose names do not change while the program
# runs; the check compares the container with a new listing. mx_young_gap
# (matrix.c) leaves the young budget G bytes short of full, so that the
# listing's own allocations meet the young collection where the cell
# wants it: G of 32 or less, at the buffer's allocation (the array object
# made just before it is promoted, then names the young buffer); G a
# little more than the array object and its buffer, at the first name's.
DIRS_MAKE = """lib mxd {
  fun mx_young_gap(g: Int)
}

fn dir: String {
  "/proc/self"
}

fn listing: Array(String) {
  fs.list(dir()) ?? ["none"]
}

fn make(n: Int): Box {
  Box.new(listing())
}

fn model0(n: Int): Array(Int) {
  [0]
}

fn check(b: Box, m: Array(Int)): Int {
  xs = b.c
  ys = listing()
  bad = 0
  if xs.size != ys.size || xs.size < 2 {
    bad += 1000
  }
  for i in 0..xs.size {
    if i < ys.size && xs[i] != ys[i] {
      bad += 1
    }
  }
  bad
}

// The budget's edge where the mode has one (not under the stress mode,
// whose every allocation collects, nor with the nursery off).
fn edge_mode: Bool {
  if stressed() {
    return false
  }
  if n = process.env("AVANT_NURSERY") {
    return n != "0"
  }
  true
}
"""

J = "  j = (r * 5 + 1) % b.c.size\n"

KINDS = {
    "arr": {
        "desc": "an Array(String) (a buffer of references)",
        "ct": "Array(String)", "model": "Array(Int)", "make": ARR_MAKE, "target": 1,
        "prims": {
            "grow_large": ("pushes in the first round that grow the buffer past the large-object size (a young large buffer the container names)",
                           "  if r == 0 {\n    for k in 0..1500 {\n      b.c.push(elem(c, olds))\n      m.push(c)\n    }\n  } else {\n    b.c.push(elem(c, olds))\n    m.push(c)\n  }\n", {}),
            "reverse_only": ("one reverse, in the first round (eight would give the first order back; no store before it since the last complete collection, so the move or removal itself must tell the collector's store log)",
                             "  if r == 0 {\n    b.c.reverse()\n    m.reverse()\n  }\n", {}),
            "sort_only": ("a String sort alone (no store before it since the last complete collection, so the move or removal itself must tell the collector's store log)",
                          "  b.c.sort()\n  m.sort((p, q) { v(p) < v(q) })\n", {}),
            "delete_only": ("a delete_at(0) alone (no store before it since the last complete collection, so the move or removal itself must tell the collector's store log)",
                            "  if b.c.size > 1 {\n    _ = b.c.delete_at(0)\n    _ = m.delete_at(0)\n  }\n", {}),
            "delete_last_only": ("a delete_at of the last element alone, which moves nothing and clears its slot (no store before it since the last complete collection, so the removal itself must tell the collector's store log)",
                                 "  if b.c.size > 1 {\n    _ = b.c.delete_at(b.c.size - 1)\n    _ = m.delete_at(m.size - 1)\n  }\n", {}),
            "pop_only": ("a pop alone (no store before it since the last complete collection, so the move or removal itself must tell the collector's store log)",
                         "  if b.c.size > 1 {\n    _ = b.c.pop()\n    _ = m.pop()\n  }\n", {}),
            "clear_only": ("a clear in round 3, else nothing (no store before it since the last complete collection, so the move or removal itself must tell the collector's store log)",
                           "  if r == 3 {\n    b.c.clear()\n    m.clear()\n  }\n", {}),
            "set": ("an element store of generated code (xs[j] = e)",
                    "  xs = b.c\n  j = (r * 5 + 1) % xs.size\n  xs[j] = elem(c, olds)\n  m[j] = c\n", {}),
            "set_field": ("an element store through a field (the runtime's set)",
                          J + "  b.c[j] = elem(c, olds)\n  m[j] = c\n", {}),
            "push": ("push within the capacity",
                     "  b.c.push(elem(c, olds))\n  m.push(c)\n", {"reserve": True}),
            "push_grow": ("push past the capacity (the buffer grows)",
                          "  for k in 0..8 {\n    b.c.push(elem(c, olds))\n    m.push(c)\n  }\n", {}),
            "insert": ("insert (the elements after it move up)",
                       "  j = (r * 3) % (b.c.size + 1)\n  b.c.insert(j, elem(c, olds))\n  m.insert(j, c)\n", {}),
            "delete_at": ("an element store, then delete_at before it (the stored element moves down)",
                          J + "  b.c[j] = elem(c, olds)\n  m[j] = c\n  k = j / 2\n  gone = b.c.delete_at(k)\n  if gone.size == 0 {\n    puts(\"never\")\n  }\n  _ = m.delete_at(k)\n", {}),
            "insert_edge": ("an insert at the last element of a card (found from the buffer's address: the elements after it move into the next card, the inserted one stays in its card)",
                            "  k = edge(b, 8)\n  if k > b.c.size {\n    k = b.c.size\n  }\n  b.c.insert(k, elem(c, olds))\n  m.insert(k, c)\n", {}),
            "insert_cross": ("an insert at the last element of a card, then an insert at 0 (the inserted element moves into the next card)",
                             "  k = edge(b, 8)\n  if k > b.c.size {\n    k = b.c.size\n  }\n  b.c.insert(k, elem(c, olds))\n  m.insert(k, c)\n  b.c.insert(0, v(1))\n  m.insert(0, 1)\n", {}),
            "delete_cross": ("a store at the first element of a card, then delete_at(0) (the stored element moves into the card before)",
                             "  k = edge(b, 8) + 1\n  if k >= b.c.size {\n    k = b.c.size - 1\n  }\n  b.c[k] = elem(c, olds)\n  m[k] = c\n  _ = b.c.delete_at(0)\n  _ = m.delete_at(0)\n", {}),
            "pop": ("two pushes and a pop (the emptied slot is cleared)",
                    "  b.c.push(elem(c, olds))\n  m.push(c)\n  b.c.push(v(c + 1))\n  if q = b.c.pop() {\n    if q.size == 0 {\n      puts(\"never\")\n    }\n  }\n", {}),
            "reverse": ("an element store, then reverse (every element moves)",
                        J + "  b.c[j] = elem(c, olds)\n  m[j] = c\n  b.c.reverse()\n  m.reverse()\n", {}),
            "sort": ("an element store, then the String sort",
                     J + "  b.c[j] = elem(c, olds)\n  m[j] = c\n  b.c.sort()\n  m.sort((p, q) { v(p) < v(q) })\n", {}),
            "sort_cmp": ("an element store, then a sort with a comparator",
                         J + "  b.c[j] = elem(c, olds)\n  m[j] = c\n  b.c.sort((p, q) { p > q })\n  m.sort((p, q) { v(p) > v(q) })\n", {}),
            "sort_by": ("an element store, then sort_by a key",
                        J + "  b.c[j] = elem(c, olds)\n  m[j] = c\n  b.c.sort_by((s) { s.size })\n  m.sort_by((p) { v(p).size })\n", {}),
            "concat": ("concat of a fresh array",
                       "  ys: Array(String) = []\n  ys.push(elem(c, olds))\n  ys.push(elem(c, olds))\n  b.c.concat(ys)\n  m.push(c)\n  m.push(c)\n", {}),
            "dup": ("an element store, then the container replaced by its dup",
                    J + "  b.c[j] = elem(c, olds)\n  m[j] = c\n  b.c = b.c.dup()\n", {}),
            "slice": ("an element store, then the container replaced by a slice of it",
                      J + "  b.c[j] = elem(c, olds)\n  m[j] = c\n  b.c = b.c[1..]\n  _ = m.delete_at(0)\n", {}),
            "clear": ("push, with a clear in round 3",
                      "  if r == 3 {\n    b.c.clear()\n    m.clear()\n  }\n  b.c.push(elem(c, olds))\n  m.push(c)\n", {}),
            "fill": ("fill with the element",
                     "  b.c.fill(elem(c, olds))\n  for k in 0..m.size {\n    m[k] = c\n  }\n", {}),
            "reserve": ("an element store, then reserve (the buffer grows)",
                        J + "  b.c[j] = elem(c, olds)\n  m[j] = c\n  b.c.reserve(b.c.size * 2 + 8)\n", {}),
            "delete_if": ("an element store, then delete_if of another element (the rest move down)",
                          J + "  b.c[j] = elem(c, olds)\n  m[j] = c\n  d = m[(j + 1) % m.size]\n  ds = v(d)\n  b.c.delete_if((s) { s == ds })\n  m.delete_if((p) { p == d })\n", {}),
            "build_return": ("an element store, then the container replaced by an Array(String).new(n, block) whose block gives each element by a return (under mature allocation the new buffer is born old, and its stores' barrier alone remembers it)",
                             J + "  b.c[j] = elem(c, olds)\n  m[j] = c\n  xs = b.c\n  b.c = Array(String).new(xs.size, (i) {\n    if i < 0 {\n      return \"\"\n    }\n    return xs[i]\n  })\n", {}),
        },
    },
    "ent": {
        "desc": "an Array(Entry) of a struct holding a String (an element buffer)",
        "decl": ENTRY, "ct": "Array(Entry)", "model": "Array(Int)", "make": ENT_MAKE, "target": 1,
        "prims": {
            "method": ("a struct method storing into its receiver, an element in place (xs[j].rename(e))",
                       J + '  b.c[j].rename(elem(c, olds), c)\n  m[j] = c\n', {}),
            "grow_large": ("pushes in the first round that grow the buffer past the large-object size (a young large buffer the container names)",
                           "  if r == 0 {\n    for k in 0..1000 {\n      b.c.push(Entry { name: elem(c, olds), n: c })\n      m.push(c)\n    }\n  } else {\n    b.c.push(Entry { name: elem(c, olds), n: c })\n    m.push(c)\n  }\n", {}),
            "reverse_only": ("one reverse, in the first round (eight would give the first order back; no store before it since the last complete collection, so the move or removal itself must tell the collector's store log)",
                             "  if r == 0 {\n    b.c.reverse()\n    m.reverse()\n  }\n", {}),
            "delete_only": ("a delete_at(0) alone (no store before it since the last complete collection, so the move or removal itself must tell the collector's store log)",
                            "  if b.c.size > 1 {\n    gone = b.c.delete_at(0)\n    if gone.name.size == 0 {\n      puts(\"never\")\n    }\n    _ = m.delete_at(0)\n  }\n", {}),
            "set": ("an element store of generated code (xs[j] = a struct)",
                    "  xs = b.c\n  j = (r * 5 + 1) % xs.size\n  xs[j] = Entry { name: elem(c, olds), n: c }\n  m[j] = c\n", {}),
            "set_field": ("an element store through a field",
                          J + "  b.c[j] = Entry { name: elem(c, olds), n: c }\n  m[j] = c\n", {}),
            "elem_field": ("a store into a field of an element (xs[j].name = e)",
                           J + "  b.c[j].n = c\n  b.c[j].name = elem(c, olds)\n  m[j] = c\n", {}),
            "push": ("push within the capacity",
                     "  b.c.push(Entry { name: elem(c, olds), n: c })\n  m.push(c)\n", {"reserve": True}),
            "push_grow": ("push past the capacity",
                          "  for k in 0..8 {\n    b.c.push(Entry { name: elem(c, olds), n: c })\n    m.push(c)\n  }\n", {}),
            "insert": ("insert (the elements after it move up)",
                       "  j = (r * 3) % (b.c.size + 1)\n  b.c.insert(j, Entry { name: elem(c, olds), n: c })\n  m.insert(j, c)\n", {}),
            "delete_at": ("an element store, then delete_at before it",
                          J + "  b.c[j] = Entry { name: elem(c, olds), n: c }\n  m[j] = c\n  k = j / 2\n  gone = b.c.delete_at(k)\n  if gone.name.size == 0 {\n    puts(\"never\")\n  }\n  _ = m.delete_at(k)\n", {}),
            "insert_edge": ("an insert at the last element of a card (found from the buffer's address: the elements after it move into the next card, the inserted one stays in its card)",
                            "  k = edge(b, 16)\n  if k > b.c.size {\n    k = b.c.size\n  }\n  b.c.insert(k, Entry { name: elem(c, olds), n: c })\n  m.insert(k, c)\n", {}),
            "insert_cross": ("an insert at the last element of a card, then an insert at 0 (the inserted element moves into the next card)",
                             "  k = edge(b, 16)\n  if k > b.c.size {\n    k = b.c.size\n  }\n  b.c.insert(k, Entry { name: elem(c, olds), n: c })\n  m.insert(k, c)\n  b.c.insert(0, Entry { name: v(1), n: 1 })\n  m.insert(0, 1)\n", {}),
            "delete_cross": ("a store at the first element of a card, then delete_at(0) (the stored element moves into the card before)",
                             "  k = edge(b, 16) + 1\n  if k >= b.c.size {\n    k = b.c.size - 1\n  }\n  b.c[k] = Entry { name: elem(c, olds), n: c }\n  m[k] = c\n  _ = b.c.delete_at(0)\n  _ = m.delete_at(0)\n", {}),
            "reverse": ("an element store, then reverse",
                        J + "  b.c[j] = Entry { name: elem(c, olds), n: c }\n  m[j] = c\n  b.c.reverse()\n  m.reverse()\n", {}),
            "sort_cmp": ("an element store, then a sort with a comparator",
                         J + "  b.c[j] = Entry { name: elem(c, olds), n: c }\n  m[j] = c\n  b.c.sort((p, q) { p.n < q.n })\n  m.sort((p, q) { p < q })\n", {}),
            "concat": ("concat of a fresh array",
                       "  ys: Array(Entry) = []\n  ys.push(Entry { name: elem(c, olds), n: c })\n  b.c.concat(ys)\n  m.push(c)\n", {}),
            "dup": ("an element store, then the container replaced by its dup",
                    J + "  b.c[j] = Entry { name: elem(c, olds), n: c }\n  m[j] = c\n  b.c = b.c.dup()\n", {}),
            "push_fresh": ("the container replaced by a fresh array that one push fills with its first element (the push grows the empty array: under mature allocation the new buffer is born old, and the push's own barrier alone remembers it)",
                           "  ys: Array(Entry) = []\n  ys.push(b.c[0])\n  b.c = ys\n  k = m[0]\n  m.clear()\n  m.push(k)\n", {}),
        },
    },
    "uni": {
        "desc": "an Array(String | Int) (a buffer of unions)",
        "ct": "Array(String | Int)", "model": "Array(Int)", "make": UNI_MAKE, "target": 1,
        "prims": {
            "set": ("an element store of generated code (xs[j] = a union of a String)",
                    "  xs = b.c\n  j = (r * 5 + 1) % xs.size\n  xs[j] = elem(c, olds)\n  m[j] = c\n", {}),
            "set_field": ("an element store through a field",
                          J + "  b.c[j] = elem(c, olds)\n  m[j] = c\n", {}),
            "push_grow": ("push past the capacity",
                          "  for k in 0..8 {\n    b.c.push(elem(c, olds))\n    m.push(c)\n  }\n", {}),
            "insert": ("insert",
                       "  j = (r * 3) % (b.c.size + 1)\n  b.c.insert(j, elem(c, olds))\n  m.insert(j, c)\n", {}),
            "insert_edge": ("an insert at the last element of a card (found from the buffer's address: the elements after it move into the next card, the inserted one stays in its card)",
                            "  k = edge(b, 16)\n  if k > b.c.size {\n    k = b.c.size\n  }\n  b.c.insert(k, elem(c, olds))\n  m.insert(k, c)\n", {}),
            "insert_cross": ("an insert at the last element of a card, then an insert at 0 (the inserted element moves into the next card)",
                             "  k = edge(b, 16)\n  if k > b.c.size {\n    k = b.c.size\n  }\n  b.c.insert(k, elem(c, olds))\n  m.insert(k, c)\n  b.c.insert(0, v(1))\n  m.insert(0, 1)\n", {}),
            "delete_cross": ("a store at the first element of a card, then delete_at(0) (the stored element moves into the card before)",
                             "  k = edge(b, 16) + 1\n  if k >= b.c.size {\n    k = b.c.size - 1\n  }\n  b.c[k] = elem(c, olds)\n  m[k] = c\n  _ = b.c.delete_at(0)\n  _ = m.delete_at(0)\n", {}),
            "reverse": ("an element store, then reverse",
                        J + "  b.c[j] = elem(c, olds)\n  m[j] = c\n  b.c.reverse()\n  m.reverse()\n", {}),
        },
    },
    "hss": {
        "desc": "a Hash(String, String)",
        "ct": "Hash(String, String)", "model": "Hash(Int, Int)", "make": HSS_MAKE, "target": 2,
        "prims": {
            "clear_only": ("a clear in round 3, then stores (no store before it since the last complete collection, so the move or removal itself must tell the collector's store log)",
                           "  if r == 3 {\n    b.c.clear()\n    m.clear()\n  }\n  if r > 3 {\n    k = 700000 + r\n    b.c[key(k)] = elem(c, olds)\n    m[k] = c\n  }\n", {}),
            "compact_epoch": ("deletes of half the keys, a complete collection, then stores under as many new keys and more (the table compacts where it is after the collection: no store before it since the last complete collection, so the move or removal itself must tell the collector's store log)",
                              "  ks: Array(Int) = []\n  for k, x in m {\n    if x >= 0 {\n      ks.push(k)\n    }\n  }\n  d = ks.size / 2\n  for i in 0..d {\n    _ = b.c.delete(key(ks[i * 2]))\n    _ = m.delete(ks[i * 2])\n  }\n  mx.avant_gc_collect()\n  for i in 0..d + 8 {\n    k = 700000 + r * 10000 + i\n    b.c[key(k)] = elem(c, olds)\n    m[k] = c\n  }\n", {}),
            "compact_full": ("deletes of half the keys, then stores under as many new ones and more (the table fills and compacts where it is)",
                             "  ks: Array(Int) = []\n  for k, x in m {\n    if x >= 0 {\n      ks.push(k)\n    }\n  }\n  d = ks.size / 2\n  for i in 0..d {\n    _ = b.c.delete(key(ks[i * 2]))\n    _ = m.delete(ks[i * 2])\n  }\n  for i in 0..d + 8 {\n    k = 700000 + r * 10000 + i\n    b.c[key(k)] = elem(c, olds)\n    m[k] = c\n  }\n", {}),
            "set_new": ("a store under a new key",
                        "  k = 700000 + r\n  b.c[key(k)] = elem(c, olds)\n  m[k] = c\n", {}),
            "set_old": ("a store under a key it holds (the value replaced)",
                        "  k = (r * 5 + 1) % m.size\n  b.c[key(k)] = elem(c, olds)\n  m[k] = c\n", {}),
            "set_slice": ("a store under a new key written as a slice",
                          "  k = 700000 + r\n  long = \"${key(k)}-tail\"\n  b.c[long[0..key(k).size]] = elem(c, olds)\n  m[k] = c\n", {}),
            "grow": ("stores under many new keys (the table grows and its entries move)",
                     "  for i in 0..40 {\n    k = 700000 + r * 100 + i\n    b.c[key(k)] = elem(c, olds)\n    m[k] = c\n  }\n", {}),
            "compact": ("deletes, then stores under new keys (the table compacts)",
                        "  for i in 0..m.size / 2 {\n    k = (r * 7 + i * 3) % 700000\n    _ = b.c.delete(key(k))\n    _ = m.delete(k)\n  }\n  for i in 0..12 {\n    k = 700000 + r * 100 + i\n    b.c[key(k)] = elem(c, olds)\n    m[k] = c\n  }\n", {}),
            "delete": ("a store, then a delete of another key",
                       "  k = 700000 + r\n  b.c[key(k)] = elem(c, olds)\n  m[k] = c\n  d = (r * 5 + 1) % 16\n  _ = b.c.delete(key(d))\n  _ = m.delete(d)\n", {}),
            "values": ("stores, then the container replaced by a hash rebuilt from keys() and values()",
                       "  k = 700000 + r\n  b.c[key(k)] = elem(c, olds)\n  m[k] = c\n  ks = b.c.keys()\n  vs = b.c.values()\n  h = Hash(String, String).new()\n  for i in 0..ks.size {\n    h[ks[i]] = vs[i]\n  }\n  b.c = h\n", {}),
        },
    },
    "hsi": {
        "desc": "a Hash(String, Int) whose keys are the elements",
        "ct": "Hash(String, Int)", "model": "Hash(Int, Int)", "make": HSI_MAKE, "target": 1,
        "prims": {
            "inc_new": ("inc of a new key",
                        "  x = b.c.inc(elem(c, olds))\n  m[c] = (m[c] ?? 0) + 1\n  if x == 0 {\n    puts(\"never\")\n  }\n", {}),
            "inc_slice": ("inc of a new key written as a slice",
                          "  long = \"${elem(c, olds)}-tail\"\n  x = b.c.inc(long[0..v(c).size])\n  m[c] = (m[c] ?? 0) + 1\n  if x == 0 {\n    puts(\"never\")\n  }\n", {}),
        },
    },
    "his": {
        "desc": "a Hash(Int, String)",
        "ct": "Hash(Int, String)", "model": "Hash(Int, Int)", "make": HIS_MAKE, "target": 2,
        "prims": {
            "clear_only": ("a clear in round 3, then stores (no store before it since the last complete collection, so the move or removal itself must tell the collector's store log)",
                           "  if r == 3 {\n    b.c.clear()\n    m.clear()\n  }\n  if r > 3 {\n    k = 700000 + r\n    b.c[key(k)] = elem(c, olds)\n    m[k] = c\n  }\n", {}),
            "compact_epoch": ("deletes of half the keys, a complete collection, then stores under as many new keys and more (the table compacts where it is after the collection: no store before it since the last complete collection, so the move or removal itself must tell the collector's store log)",
                              "  ks: Array(Int) = []\n  for k, x in m {\n    if x >= 0 {\n      ks.push(k)\n    }\n  }\n  d = ks.size / 2\n  for i in 0..d {\n    _ = b.c.delete(key(ks[i * 2]))\n    _ = m.delete(ks[i * 2])\n  }\n  mx.avant_gc_collect()\n  for i in 0..d + 8 {\n    k = 700000 + r * 10000 + i\n    b.c[key(k)] = elem(c, olds)\n    m[k] = c\n  }\n", {}),
            "compact_full": ("deletes of half the keys, then stores under as many new ones and more (the table fills and compacts where it is)",
                             "  ks: Array(Int) = []\n  for k, x in m {\n    if x >= 0 {\n      ks.push(k)\n    }\n  }\n  d = ks.size / 2\n  for i in 0..d {\n    _ = b.c.delete(key(ks[i * 2]))\n    _ = m.delete(ks[i * 2])\n  }\n  for i in 0..d + 8 {\n    k = 700000 + r * 10000 + i\n    b.c[key(k)] = elem(c, olds)\n    m[k] = c\n  }\n", {}),
            "set_new": ("a store under a new key",
                        "  k = 700000 + r\n  b.c[key(k)] = elem(c, olds)\n  m[k] = c\n", {}),
            "set_old": ("a store under a key it holds",
                        "  k = (r * 5 + 1) % m.size\n  b.c[key(k)] = elem(c, olds)\n  m[k] = c\n", {}),
            "grow": ("stores under many new keys (the table grows)",
                     "  for i in 0..40 {\n    k = 700000 + r * 100 + i\n    b.c[key(k)] = elem(c, olds)\n    m[k] = c\n  }\n", {}),
        },
    },
    "hxs": {
        "desc": "a Hash(Key, String) with a struct key holding a String",
        "ct": "Hash(Key, String)", "model": "Hash(Int, Int)", "make": HXS_MAKE, "target": 1,
        "prims": {
            "compact_full": ("deletes of half the keys, then stores under as many new ones and more (the table fills and compacts where it is)",
                             "  ks: Array(Int) = []\n  for k, x in m {\n    if x >= 0 {\n      ks.push(k)\n    }\n  }\n  d = ks.size / 2\n  for i in 0..d {\n    _ = b.c.delete(key(ks[i * 2]))\n    _ = m.delete(ks[i * 2])\n  }\n  for i in 0..d + 8 {\n    k = 700000 + r * 10000 + i\n    b.c[key(k)] = elem(c, olds)\n    m[k] = c\n  }\n", {}),
            "set_new": ("a store under a new struct key",
                        "  b.c[Key { s: elem(c, olds), i: c }] = v(c)\n  m[c] = c\n", {}),
            "grow": ("stores under many new struct keys (the table grows)",
                     "  for i in 0..40 {\n    k = 700000 + r * 100 + i\n    b.c[key(k)] = elem(c, olds)\n    m[k] = c\n  }\n", {}),
            "compact": ("deletes, then stores under new struct keys",
                        "  for i in 0..m.size / 2 {\n    k = (r * 7 + i * 3) % 700000\n    _ = b.c.delete(key(k))\n    _ = m.delete(k)\n  }\n  for i in 0..12 {\n    k = 700000 + r * 100 + i\n    b.c[key(k)] = elem(c, olds)\n    m[k] = c\n  }\n", {}),
            "grow_until": ("stores under new struct keys until the table grows into new buffers (in the first two rounds; under mature allocation a large container's new key buffer is born old, and the moved entries' own barriers alone mark its cards)",
                           "  a = mx.mx_addr(b, target())\n  i = 0\n  lim = 1\n  if r < 2 {\n    lim = 5000\n  }\n  while i < lim && (i == 0 || mx.mx_addr(b, target()) == a) {\n    k = 700000 + r * 10000 + i\n    b.c[key(k)] = elem(c, olds)\n    m[k] = c\n    i += 1\n  }\n", {}),
        },
    },
    "hse": {
        "desc": "a Hash(String, Entry) with struct values holding a String",
        "decl": ENTRY, "ct": "Hash(String, Entry)", "model": "Hash(Int, Int)", "make": HSE_MAKE, "target": 2,
        "prims": {
            "compact_full": ("deletes of half the keys, then stores under as many new ones and more (the table fills and compacts where it is)",
                             "  ks: Array(Int) = []\n  for k, x in m {\n    if x >= 0 {\n      ks.push(k)\n    }\n  }\n  d = ks.size / 2\n  for i in 0..d {\n    _ = b.c.delete(key(ks[i * 2]))\n    _ = m.delete(ks[i * 2])\n  }\n  for i in 0..d + 8 {\n    k = 700000 + r * 10000 + i\n    b.c[key(k)] = Entry { name: elem(c, olds), n: c }\n    m[k] = c\n  }\n", {}),
            "set_new": ("a store of a struct value under a new key",
                        "  k = 700000 + r\n  b.c[key(k)] = Entry { name: elem(c, olds), n: c }\n  m[k] = c\n", {}),
            "set_old": ("a store of a struct value under a key it holds",
                        "  k = (r * 5 + 1) % m.size\n  b.c[key(k)] = Entry { name: elem(c, olds), n: c }\n  m[k] = c\n", {}),
            "grow": ("stores of struct values under many new keys (the table grows)",
                     "  for i in 0..40 {\n    k = 700000 + r * 100 + i\n    b.c[key(k)] = Entry { name: elem(c, olds), n: c }\n    m[k] = c\n  }\n", {}),
            "grow_until": ("stores of struct values under new keys until the table grows into new buffers (in the first two rounds; under mature allocation a large container's new value buffer is born old, and the growth's one barrier of the whole buffer alone counts its cards)",
                           "  a = mx.mx_addr(b, target())\n  i = 0\n  lim = 1\n  if r < 2 {\n    lim = 5000\n  }\n  while i < lim && (i == 0 || mx.mx_addr(b, target()) == a) {\n    k = 700000 + r * 10000 + i\n    b.c[key(k)] = Entry { name: elem(c, olds), n: c }\n    m[k] = c\n    i += 1\n  }\n", {}),
        },
    },
    "huk": {
        "desc": "a Hash(UKey, String) whose key defines its own equality and hash",
        "ct": "Hash(UKey, String)", "model": "Hash(Int, Int)", "make": HUK_MAKE, "target": 2,
        "prims": {
            "compact_full": ("deletes of half the keys, then stores under as many new ones and more (the table fills and compacts where it is)",
                             "  ks: Array(Int) = []\n  for k, x in m {\n    if x >= 0 {\n      ks.push(k)\n    }\n  }\n  d = ks.size / 2\n  for i in 0..d {\n    _ = b.c.delete(key(ks[i * 2]))\n    _ = m.delete(ks[i * 2])\n  }\n  for i in 0..d + 8 {\n    k = 700000 + r * 10000 + i\n    b.c[key(k)] = elem(c, olds)\n    m[k] = c\n  }\n", {}),
            "set_new": ("a store under a new key",
                        "  k = 700000 + r\n  b.c[key(k)] = elem(c, olds)\n  m[k] = c\n", {}),
            "set_old": ("a store under a key it holds",
                        "  k = (r * 5 + 1) % m.size\n  b.c[key(k)] = elem(c, olds)\n  m[k] = c\n", {}),
            "grow": ("stores under many new keys (the table grows)",
                     "  for i in 0..40 {\n    k = 700000 + r * 100 + i\n    b.c[key(k)] = elem(c, olds)\n    m[k] = c\n  }\n", {}),
        },
    },
    "fresh": {
        "desc": "the Array(String) a split or a fields of the container's text makes (a fresh buffer the runtime fills), stored in place of the container",
        "ct": "Array(String)", "model": "Array(Int)", "make": FRESH_MAKE, "target": 1,
        "prims": {
            "split": ("an element store, then the container replaced by the split of its text",
                      J + "  b.c[j] = elem(c, olds)\n  m[j] = c\n  t = Buf.new()\n  for i in 0..b.c.size {\n    if i > 0 {\n      t.push_byte(44)\n    }\n    t.push_str(b.c[i])\n  }\n  b.c = t.to_s().split(\",\")\n", {}),
            "values": ("an element store, then the container replaced by the values() of a hash of its elements",
                       J + "  b.c[j] = elem(c, olds)\n  m[j] = c\n  h = Hash(Int, String).new()\n  for i in 0..b.c.size {\n    h[i] = b.c[i]\n  }\n  b.c = h.values()\n", {}),
            "keys": ("an element store, then the container replaced by the keys() of a hash keyed by its elements",
                     J + "  b.c[j] = elem(c, olds)\n  m[j] = c\n  h = Hash(String, Int).new()\n  for i in 0..b.c.size {\n    h[b.c[i]] = i\n  }\n  b.c = h.keys()\n", {}),
            "fields": ("an element store, then the container replaced by the fields of its text",
                       J + "  b.c[j] = elem(c, olds)\n  m[j] = c\n  t = Buf.new()\n  for i in 0..b.c.size {\n    t.push_str(\" \")\n    t.push_str(b.c[i])\n  }\n  b.c = t.to_s().fields()\n", {}),
        },
    },
    "views": {
        "desc": "an Array(String) of long Strings, into which a view of one of its own young elements is stored (a view is a small object naming its base)",
        "ct": "Array(String)", "model": "Array(Int)", "make": VIEWS_MAKE, "target": 1,
        "prims": {
            "view": ("a slice of a long element (a view of it) stored into another element",
                     J + "  k = (j + 1) % b.c.size\n  w = b.c[k]\n  if m[k] >= 0 {\n    b.c[j] = w[0..w.size - 1]\n    m[j] = -m[k] - 1\n  }\n", {}),
        },
    },
    "chr": {
        "desc": "the Array(String) chars() makes of a text (a fresh buffer the runtime fills)",
        "ct": "Array(String)", "model": "Array(Int)", "make": CHR_MAKE, "target": 1,
        "prims": {
            "chars": ("the container replaced by the chars of its own text",
                      "  t = Buf.new()\n  for x in b.c {\n    t.push_str(x)\n  }\n  b.c = t.to_s().chars()\n", {}),
        },
    },
    "calls": {
        "desc": "an Array(String) of round-trip results of the runtime's String, Buf, hash, base64 and zlib calls",
        "import": "import std.base64\nimport std.zlib", "ct": "Array(String)", "model": "Array(Int)", "make": CALLS_MAKE, "target": 1,
        "prims": {
            'b64': ('to_base64 and from_base64 of a young String',
                       '  t = lv(c).bytes.to_base64()\n  if raw = t.bytes.from_base64() {\n    keep(b, m, c, String.from_utf8(raw) ?? "")\n  }\n', {}),
            'b64_into': ('to_base64_into and from_base64_into a Buf',
                       '  x = lv(c).bytes\n  e = Buf.new()\n  switch x.to_base64_into(e) {\n    case base64.Base64Error { puts("never") }\n    else { }\n  }\n  t = e.to_s().bytes\n  d = Buf.new()\n  switch t.from_base64_into(d) {\n    case base64.Base64Error { puts("never") }\n    else { }\n  }\n  keep(b, m, c, d.to_s())\n', {}),
            'b64url': ('to_base64_url and from_base64_url of a young String',
                       '  t = lv(c).bytes.to_base64_url()\n  if raw = t.bytes.from_base64_url() {\n    keep(b, m, c, String.from_utf8(raw) ?? "")\n  }\n', {}),
            'b64url_into': ('to_base64_url_into and from_base64_url_into a Buf',
                       '  x = lv(c).bytes\n  e = Buf.new()\n  switch x.to_base64_url_into(e) {\n    case base64.Base64Error { puts("never") }\n    else { }\n  }\n  t = e.to_s().bytes\n  d = Buf.new()\n  switch t.from_base64_url_into(d) {\n    case base64.Base64Error { puts("never") }\n    else { }\n  }\n  keep(b, m, c, d.to_s())\n', {}),
            'zlib': ('compress and uncompress of a young String',
                       '  if z = lv(c).bytes.compress(), back = z.uncompress(), text = String.from_utf8(back) {\n    keep(b, m, c, text)\n  }\n', {}),
            'zlib_into': ('compress_into and uncompress_into a Buf',
                       '  x = lv(c).bytes\n  e = Buf.new()\n  switch x.compress_into(e) {\n    case zlib.ZlibError { puts("never") }\n    else { }\n  }\n  t = e.to_bytes()\n  d = Buf.new()\n  switch t.uncompress_into(d) {\n    case zlib.ZlibError { puts("never") }\n    else { }\n  }\n  keep(b, m, c, d.to_s())\n', {}),
            'buf_ops': ('a Buf built by push_bytes of another Buf, a slice and to_buf',
                       '  x = lv(c).bytes.to_buf()\n  g = Buf.new()\n  g.push_bytes(x)\n  z = g[0..g.size]\n  keep(b, m, c, z.to_s())\n', {}),
            'replace': ('replace with a young text, pattern and replacement',
                       '  x = "${lv(c)}@@"\n  f = "@".repeat(2)\n  t = "-".repeat(1)\n  keep(b, m, c, x.replace(f, t).delete_suffix("-"))\n', {}),
            'pad': ('pad_left and strip_left of a young String',
                       '  x = lv(c)\n  p = x.pad_left(x.size + 3)\n  keep(b, m, c, p.strip_left())\n', {}),
            'join': ('split and join with a young separator',
                       '  x = lv(c)\n  sep = "-".repeat(1)\n  parts = x.split(sep)\n  keep(b, m, c, parts.join(sep))\n', {}),
            'lines': ('lines of a young text',
                       '  x = "${lv(c)}\\nrest"\n  ls = x.lines()\n  keep(b, m, c, ls[0])\n', {}),
            'code_points': ('code_points of a young String, written back',
                       '  x = lv(c)\n  cp = x.code_points()\n  g = Buf.new()\n  for k in cp {\n    g.push_byte(k)\n  }\n  keep(b, m, c, g.to_s())\n', {}),
            'cat_int': ('an interpolation of a young String and an Int, cut back',
                       '  x = lv(c)\n  t = "${x}${c}"\n  keep(b, m, c, t[0..x.size])\n', {}),
            'hash_ops': ("a String-keyed hash's store, inc and lookup with young keys",
                       '  k = lv(c)\n  h = Hash(String, String).new()\n  h[k] = lv(c)\n  n = Hash(String, Int).new()\n  _ = n.inc(k)\n  _ = n.inc(lv(c))\n  if (n[k] ?? 0) == 2 {\n    keep(b, m, c, h[lv(c)] ?? "")\n  }\n', {}),
            'slice_push': ('push_slice of a young String into a Buf',
                       '  t = "pre-${lv(c)}-post"\n  g = Buf.new()\n  g.push_slice(t, 4, t.size - 5)\n  keep(b, m, c, g.to_s())\n', {}),
            'buf_filled': ('Buf.new(n, byte), its storage allocated after the Buf (a handle across it), then a young String pushed',
                       '  g = Buf.new(6, 61)\n  g.push_str(lv(c))\n  keep(b, m, c, g.to_s().delete_prefix("======"))\n', {}),
            'zlib_checked': ('compress and uncompress of a young String, a failed round trip kept as a wrong value',
                       '  if z = lv(c).bytes.compress(), back = z.uncompress(), text = String.from_utf8(back) {\n    keep(b, m, c, text)\n  } else {\n    keep(b, m, c, "bad")\n  }\n', {}),
            'push_buf_young': ('push_bytes of a Buf made just before the call into an older Buf that grows',
                       '  g = Buf.new()\n  g.push_str("<")\n  x = lv(c).bytes.to_buf()\n  g.push_bytes(x)\n  keep(b, m, c, g.to_s().delete_prefix("<"))\n', {}),
            'cat_int_nul': ('an interpolation of a text holding a NUL byte and an Int (the text is a fresh String, built just before the call)',
                       '  t = "q\\0${c}"\n  w = c.to_s()\n  if t.size == w.size + 2 && t[0] == 113 && t[1] == 0 && t[2..t.size] == w {\n    keep(b, m, c, lv(c))\n  } else {\n    keep(b, m, c, t)\n  }\n', {}),
            'replace_to': ('replace with a young replacement made just before the call',
                       '  x = "${lv(c)}@@"\n  f = "@".repeat(2)\n  t = "-".repeat(2)\n  keep(b, m, c, x.replace(f, t).delete_suffix("--"))\n', {}),
            'join_sep': ('join with a young separator made just before the call',
                       '  parts = lv(c).split("-")\n  sep = "-".repeat(2)\n  keep(b, m, c, parts.join(sep).replace("--", "-"))\n', {}),
        },
    },
    "xcalls": {
        "desc": "an Array(String) of the results of runtime calls on arguments made just before the call: Buf calls and a file copy reached through a lib declaration, process capture, a C String pointing inside a heap String",
        "import": "import std.sync\nimport std.fs", "decl": XCALLS_DECL, "ct": "Array(String)", "model": "Array(Int)", "make": CALLS_MAKE, "target": 1,
        "prims": {
            'set_ident': ('avant_buf_set_ident on a Buf made just before the call, whose growth collects',
                       '  g = Buf.new()\n  rtb.avant_buf_set_ident(g, 40)\n  e = Buf.new()\n  for k in 0..40 {\n    e.push_byte(k)\n  }\n  if g.to_s() == e.to_s() {\n    keep(b, m, c, lv(c))\n  } else {\n    keep(b, m, c, "bad")\n  }\n', {}),
            'fill_appends': ('avant_buf_fill_appends five times, each argument in turn made just before the call',
                       '  ok = true\n  for w in 0..5 {\n    if fill_one(w) != "!\\"" {\n      ok = false\n    }\n  }\n  if ok {\n    keep(b, m, c, lv(c))\n  } else {\n    keep(b, m, c, "bad")\n  }\n', {}),
            'copy_ranges': ('avant_buf_copy_ranges five times, each argument in turn made just before the call',
                       '  ok = true\n  for w in 0..5 {\n    if copy_one(w) != "ab" {\n      ok = false\n    }\n  }\n  if ok {\n    keep(b, m, c, lv(c))\n  } else {\n    keep(b, m, c, "bad")\n  }\n', {}),
            'c_str_inside': ("libc's strchr of a young String: the C result points inside the heap String, so the call's result is a copy made while the String is a handle",
                       '  t = "#@${lv(c)}"\n  keep(b, m, c, cstr.strchr(t, 64).delete_prefix("@"))\n', {}),
            'fs_copy': ('avant_fs_copy of the program to a destination path made just before the call, while a task allocates (its collections move the young path during the copy, which runs in a native region; the path names the process, so runs of the program at once never share it)',
                       '  src = process.args()[0]\n  ch = sync.Channel(Int).new(4)\n  h = spawn {\n    _ = ch.send(1)\n    t = 0\n    for k in 0..400 {\n      t += lv(k).size\n    }\n    t\n  }\n  _ = ch.recv()\n  dst = "${src}.copy-${cstr.getpid()}-${c}"\n  st = rtb.avant_fs_copy(src, dst)\n  _ = h.join()\n  ok = st == 0 && fs.exists(dst)\n  _ = fs.delete(dst)\n  if ok {\n    keep(b, m, c, lv(c))\n  } else {\n    keep(b, m, c, "bad")\n  }\n', {}),
            'output_into': ('process.output_into a Buf made just before the call (the capture appends into it, growing it)',
                       '  ar = ["-c", "printf %s ${lv(c)}"]\n  err = Buf.new()\n  out = Buf.new()\n  st = process.output_into("sh", ar, out, err) ?? -1\n  if st == 0 {\n    keep(b, m, c, out.to_s())\n  } else {\n    keep(b, m, c, "bad")\n  }\n', {}),
        },
    },
    "handles": {
        "desc": "an Array(String) of the results of the runtime's hash and array calls that keep an argument in C across an allocation, each argument made just before the call (or made and filled in a region where nothing collects), so under the stress mode the call's own allocation is the first collection that moves it",
        "decl": HANDLES_DECL, "ct": "Array(String)", "model": "Array(Int)", "make": CALLS_MAKE, "target": 1,
        "prims": {
            "slot_sk": ("a struct value stored under a String key into a hash made just before (the hash's slot entry, whose growth moves it)",
                        '  e = Entry { name: lv(c), n: c }\n  k = "k${c}"\n  h = Hash(String, Entry).new()\n  h[k] = e\n  got = "bad"\n  if x = h[k] {\n    if x.n == c {\n      got = x.name\n    }\n  }\n  keep(b, m, c, got)\n', {}),
            "slot_ik": ("a struct value stored under an Int key into a hash made just before",
                        '  e = Entry { name: lv(c), n: c }\n  h = Hash(Int, Entry).new()\n  h[c] = e\n  got = "bad"\n  if x = h[c] {\n    if x.n == c {\n      got = x.name\n    }\n  }\n  keep(b, m, c, got)\n', {}),
            "slot_xk": ("a struct value stored under a struct key into a hash made just before",
                        '  e = Entry { name: lv(c), n: c }\n  k = Key { s: "k${c}", i: c }\n  h = Hash(Key, Entry).new()\n  h[k] = e\n  got = "bad"\n  if x = h[k] {\n    if x.n == c {\n      got = x.name\n    }\n  }\n  keep(b, m, c, got)\n', {}),
            "slot_uk": ("a struct value stored under a key with its own equality and hash into a hash made just before",
                        '  e = Entry { name: lv(c), n: c }\n  k = CKey { s: "k${c}", i: c, hot: false }\n  h = Hash(CKey, Entry).new()\n  h[k] = e\n  got = "bad"\n  if x = h[k] {\n    if x.n == c {\n      got = x.name\n    }\n  }\n  keep(b, m, c, got)\n', {}),
            "set_ref_uk": ("a String stored under a key with its own equality and hash into a hash made just before",
                           '  val = lv(c)\n  k = CKey { s: "k${c}", i: c, hot: false }\n  h = Hash(CKey, String).new()\n  h[k] = val\n  keep(b, m, c, h[k] ?? "bad")\n', {}),
            "find_uk": ("a lookup by a key whose own hash collects, in a hash made and filled in a region where nothing collects",
                        '  kc = CKey { s: "k${c}", i: c, hot: true }\n  rgn.avant_gc_defer_enter()\n  h = Hash(CKey, String).new()\n' + FILL_CK + '  rgn.avant_gc_defer_leave()\n  keep(b, m, c, h[kc] ?? "bad")\n', {}),
            "take_uk": ("a delete by a key whose own hash collects, in a hash made and filled in a region where nothing collects",
                        '  kc = CKey { s: "k${c}", i: c, hot: true }\n  rgn.avant_gc_defer_enter()\n  h = Hash(CKey, String).new()\n' + FILL_CK + '  rgn.avant_gc_defer_leave()\n  got = h.delete(kc) ?? "bad"\n  if h.size != 3 {\n    got = "bad"\n  }\n  keep(b, m, c, got)\n', {}),
            "view_key": ("a store, an inc and a String store under a view key (a slice of a long String), each into a hash made just before (the view is copied flat first)",
                         '  w = "${lv(c)}z"\n  k = w[0..w.size - 1]\n  h = Hash(String, Int).new()\n  h[k] = c\n  n = Hash(String, Int).new()\n  _ = n.inc(k)\n  val = lv(c)\n  s = Hash(String, String).new()\n  s[k] = val\n  got = "bad"\n  if (h[lv(c)] ?? -1) == c && (n[lv(c)] ?? 0) == 1 && h.size == 1 && n.size == 1 {\n    got = s[lv(c)] ?? "bad"\n  }\n  keep(b, m, c, got)\n', {}),
            "collect": ("values() and keys() of hashes made and filled in a region where nothing collects",
                        '  rgn.avant_gc_defer_enter()\n  h = Hash(Int, String).new()\n  h[c] = lv(c)\n  rgn.avant_gc_defer_leave()\n  vs = h.values()\n  rgn.avant_gc_defer_enter()\n  g = Hash(String, Int).new()\n  g[lv(c)] = c\n  rgn.avant_gc_defer_leave()\n  ks = g.keys()\n  got = "bad"\n  if vs.size == 1 && ks.size == 1 && ks[0] == vs[0] {\n    got = vs[0]\n  }\n  keep(b, m, c, got)\n', {}),
            "push_i32": ("a push of an Int32 into an array made just before (the push's growth, the runtime's own push)",
                         '  xs: Array(Int32) = []\n  xs.push(c.to_i32())\n  got = "bad"\n  if xs.size == 1 && xs[0] == c.to_i32() {\n    got = lv(c)\n  }\n  keep(b, m, c, got)\n', {}),
            "push_ptr": ("a push of a String into an array made just before (the push's growth, the runtime's own push)",
                         '  e = lv(c)\n  xs: Array(String) = []\n  xs.push(e)\n  got = "bad"\n  if xs.size == 1 {\n    got = xs[0]\n  }\n  keep(b, m, c, got)\n', {}),
            "insert": ("an insert into an array made just before, and one into a full array made in a region where nothing collects",
                       '  e = lv(c)\n  f = lv(c)\n  xs: Array(String) = []\n  xs.insert(0, e)\n  rgn.avant_gc_defer_enter()\n  ys = ["p", "q", "r", "s"]\n  rgn.avant_gc_defer_leave()\n  ys.insert(1, f)\n  got = "bad"\n  if xs.size == 1 && ys.size == 5 && ys[0] == "p" && ys[2] == "q" && ys[4] == "s" && ys[1] == xs[0] {\n    got = xs[0]\n  }\n  keep(b, m, c, got)\n', {}),
        },
    },
    "tasks": {
        "desc": "an Array(String) of the results of tasks that wait on a gate whose object a collection moves meanwhile, or that trap, the object made in a region where nothing collects (so the collection is the first since its birth)",
        "import": "import std.sync\nimport std.time", "decl": HANDLES_DECL + TASKS_DECL, "ct": "Array(String)", "model": "Array(Int)", "make": CALLS_MAKE, "target": 1,
        "prims": {
            "gate_lock": ("a task's lock of a mutex another task holds, the mutex made in a region where nothing collects (in a block of its own, apart from the task's record, which stays in place) and moved by a young collection while the task waits",
                          '  fin = sync.Mutex(Array(Int)).new([])\n  dog = watch(fin)\n  e = lv(c)\n  res = sync.Mutex(Array(String)).new([])\n  pass = sync.Channel(sync.Mutex(Array(String))).new(1)\n  t = spawn {\n    if mt = pass.recv() {\n      mt.with (ys) {\n        ys.push(e)\n      }\n    }\n    res.with (rs) {\n      rs.push(e)\n    }\n  }\n  rgn.avant_gc_defer_enter()\n  _ = pad(2000)\n  mt = sync.Mutex(Array(String)).new([])\n  rgn.avant_gc_defer_leave()\n  mt.with (zs) {\n    if !pass.send(mt) {\n      puts("never")\n    }\n    time.sleep_ms(30)\n    mx.avant_gc_collect_young()\n  }\n  got = await_one(res)\n  _ = t.join()\n  if mt.with((ys): Int {\n    ys.size\n  }) != 1 {\n    got = "bad"\n  }\n  fin.with (d) {\n    d.push(1)\n  }\n  _ = dog.join()\n  keep(b, m, c, got)\n', {}),
            "gate_wait": ("a task's receive waiting on an empty channel made in a region where nothing collects (in a block of its own, apart from the task's record), moved by a young collection while the task waits",
                          '  fin = sync.Mutex(Array(Int)).new([])\n  dog = watch(fin)\n  e = lv(c)\n  res = sync.Mutex(Array(String)).new([])\n  pass = sync.Channel(sync.Channel(String)).new(1)\n  t = spawn {\n    tg = "bad"\n    if ch = pass.recv() {\n      tg = ch.recv() ?? "bad"\n    }\n    res.with (rs) {\n      rs.push(tg)\n    }\n  }\n  rgn.avant_gc_defer_enter()\n  _ = pad(2000)\n  ch = sync.Channel(String).new(1)\n  rgn.avant_gc_defer_leave()\n  if !pass.send(ch) {\n    puts("never")\n  }\n  time.sleep_ms(30)\n  mx.avant_gc_collect_young()\n  if !ch.send(e) {\n    puts("never")\n  }\n  got = await_one(res)\n  _ = t.join()\n  fin.with (d) {\n    d.push(1)\n  }\n  _ = dog.join()\n  keep(b, m, c, got)\n', {}),
            "task_trap": ("a task that traps (its text and site kept in its join handle as Strings), joined after collections",
                          '  k = 3 + c % 5\n  xs = [1, 2]\n  t = spawn {\n    _ = junk(200)\n    pick(xs, k)\n  }\n  time.sleep_ms(20)\n  _ = junk(2000)\n  mx.avant_gc_collect_young()\n  s = trap_of(t)\n  got = "bad"\n  if s.starts_with("index ${k} out of bounds (size 2)") {\n    got = lv(c)\n  }\n  keep(b, m, c, got)\n',
                          {"stderr_ok": "avant runtime: index "}),
        },
    },
    "big": {
        "desc": "an Array(String) into which young Strings that are large objects of their own are concatenated",
        "ct": "Array(String)", "model": "Array(Int)", "make": BIG_MAKE, "target": 1,
        "prims": {
            "concat_collect": ("a young large String concatenated (the buffer's every card counts: a barrier without a slot), then two young collections while a slot of the caller names the container (the trace reaches the remembered buffer through it, and the large String stays young at its first)",
                               "  xs = b.c\n  if y {\n    add_big(xs, c)\n    m.push(-(c + 1))\n  } else {\n    zs: Array(String) = [elem(c, olds)]\n    xs.concat(zs)\n    m.push(c)\n  }\n  mx.avant_gc_collect_young()\n  mx.avant_gc_collect_young()\n  if xs.size == 0 {\n    puts(\"never\")\n  }\n", {}),
        },
    },
    "huge": {
        "desc": "an Array(String) holding a young String of 1 MiB and more across a complete collection the growth trigger runs",
        "ct": "Array(String)", "model": "Array(Int)", "make": HUGE_MAKE, "target": 1,
        "prims": {
            "keep_full": ("in the first round, a young String of 1 MiB and more stored into an element (outside mature allocation), then mature allocation until the growth trigger runs a complete collection, which leaves that String young and must keep the element's buffer remembered (an old element of the old pool, which no round reads, is overwritten first: the old heap lost a reference, so that collection is a complete trace, not the one a held proof runs; two young collections, each after some garbage, follow before any other store into the buffer)",
                          "  if r == 0 && y {\n    olds[63] = v(c)\n    on = mature_run()\n    mx.avant_alloc_in_mature(0)\n    j = 1 % b.c.size\n    put_huge(b, j, c)\n    m[j] = -(c + 1)\n    full_by_growth()\n    for k in 0..2 {\n      if junk(2000) > 0 {\n        mx.avant_gc_collect_young()\n      }\n    }\n    if on {\n      mx.avant_alloc_in_mature(1)\n    }\n  } else {\n    j = (r * 5 + 2) % b.c.size\n    b.c[j] = elem(c, olds)\n    m[j] = c\n  }\n", {}),
        },
    },
    "set": {
        "desc": "a Set(String)",
        "ct": "Set(String)", "model": "Hash(Int, Int)", "make": SET_MAKE, "target": 1,
        "prims": {
            "add": ("add of a new element",
                    "  if !b.c.add(elem(c, olds)) && y {\n    puts(\"never\")\n  }\n  m[c] = 1\n", {}),
            "grow": ("adds of many new elements (the table grows)",
                     "  for i in 0..40 {\n    k = 700000 + r * 100 + i\n    if !b.c.add(v(k)) {\n      puts(\"never\")\n    }\n    m[k] = 1\n  }\n  if b.c.add(elem(c, olds)) {\n  }\n  m[c] = 1\n", {}),
        },
    },
    "hold": {
        "desc": "a class instance (its fields)",
        "decl": HOLD_DECL, "ct": "Holder", "model": "Array(Int)", "target": 0, "no_large": True,
        "prims": {
            "reinit": ("initialize called again on the instance (its fields stored afresh)",
                       '  h = b.c\n  h.initialize(c)\n  m[0] = c\n',
                       {"read": "if h.s != v(want) || h.en.name != v(want) || h.xs[0] != v(want) {\n    bad += 1\n  }"}),
            "literal_keep": ("an array literal of the instance's own String field stored into another field (the literal's stores take no barrier: an array born old is barriered by its allocation's slow path)",
                             '  keep = b.c.s\n  b.c.xs = [keep, keep]\n',
                             {"read": "if h.xs.size != 2 || h.xs[1] != v(want) || h.s != v(want) {\n    bad += 1\n  }"}),
            "rebuild": ("a new instance built and given the old one's String field, replacing it (stores into an object just made, which take no barrier of their own: the allocation's slow path barriers an object born old)",
                        '  keep = b.c.s\n  nh = Holder.new(c)\n  nh.s = keep\n  b.c = nh\n',
                        {"read": "if h.s != v(want) {\n    bad += 1\n  }"}),
            "struct_method": ("a struct method storing into its receiver, a struct field in place (h.en.rename(e))",
                              '  b.c.en.rename(elem(c, olds), c)\n  m[0] = c\n',
                              {"read": "if h.en.name != v(want) || h.en.n != want {\n    bad += 1\n  }"}),
            "field": ("a store into a String field",
                      "  b.c.s = elem(c, olds)\n  m[0] = c\n",
                      {"read": "if h.s != v(want) {\n    bad += 1\n  }"}),
            "struct_field": ("a struct copied into a field",
                             "  b.c.en = Entry { name: elem(c, olds), n: c }\n  m[0] = c\n",
                             {"read": "if h.en.name != v(want) || h.en.n != want {\n    bad += 1\n  }"}),
            "struct_inner": ("a store into a field of a struct field",
                             "  b.c.en.n = c\n  b.c.en.name = elem(c, olds)\n  m[0] = c\n",
                             {"read": "if h.en.name != v(want) || h.en.n != want {\n    bad += 1\n  }"}),
            "union_field": ("a union of a String stored into a field",
                            "  b.c.u = elem(c, olds)\n  m[0] = c\n",
                            {"read": "switch h.u {\n    case s: String {\n      if s != v(want) {\n        bad += 1\n      }\n    }\n    case k: Int {\n      bad += 1\n    }\n  }"}),
            "opt_field": ("an optional String stored into a field",
                          "  b.c.o = elem(c, olds)\n  m[0] = c\n",
                          {"read": "if s = h.o {\n    if s != v(want) {\n      bad += 1\n    }\n  } else {\n    bad += 1\n  }"}),
            "closure": ("a closure capturing the element stored into a field",
                        "  b.c.f = capture(elem(c, olds))\n  m[0] = c\n",
                        {"read": "if f = h.f {\n    if f() != v(want) {\n      bad += 1\n    }\n  } else {\n    bad += 1\n  }"}),
            "array_field": ("a fresh array holding the element stored into a field",
                            "  b.c.xs = [elem(c, olds)]\n  m[0] = c\n",
                            {"read": "if h.xs.size != 1 || h.xs[0] != v(want) {\n    bad += 1\n  }"}),
        },
    },
    "buf": {
        "desc": "a Buf (its storage, which a growth replaces)",
        "ct": "Buf", "model": "Array(Int)", "make": BUF_MAKE, "target": 0, "no_large": True,
        "prims": {
            "push": ("push_str of the element's bytes",
                     "  b.c.push_str(elem(c, olds))\n  b.c.push_byte(44)\n  m.push(c)\n", {}),
            "grow": ("many push_str (the storage grows)",
                     "  for k in 0..200 {\n    b.c.push_str(elem(c, olds))\n    b.c.push_byte(44)\n    m.push(c)\n  }\n", {}),
        },
    },
    "bufx": {
        "desc": "a Buf (its storage) that a runtime C call writes",
        "import": "import std.base64", "ct": "Buf", "model": "Array(Int)", "make": BUF_MAKE, "target": 0, "no_large": True,
        "prims": {
            "b64_into": ("from_base64_into the Buf of the element's text and a comma (C writes the storage: under the verifier a storage in a block first moves to its own pages, which the Buf must then remember)",
                         "  t = \"${elem(c, olds)},\".bytes.to_base64()\n  switch t.bytes.from_base64_into(b.c) {\n    case base64.Base64Error { puts(\"never\") }\n    else { }\n  }\n  m.push(c)\n", {}),
        },
    },
    "dirs": {
        "desc": "the Array(String) of a directory's names (a fresh array the runtime fills: its buffer, then each name), stored in place of the container",
        "import": "import std.fs", "ct": "Array(String)", "model": "Array(Int)", "make": DIRS_MAKE, "target": 1, "no_large": True,
        "prims": {
            "list_at_name": ("the container replaced by a new listing whose first name's allocation is the one that meets a young collection (the buffer is promoted by it and then has the other names stored into it)",
                             "  n = b.c.size\n  if edge_mode() {\n    mxd.mx_young_gap(40 + 4 * n)\n  }\n  b.c = listing()\n", {}),
        },
    },
    "mutex": {
        "desc": "an Array(String) a sync.Mutex guards",
        "import": "import std.sync", "ct": "sync.Mutex(Array(String))", "model": "Array(Int)", "make": MUTEX_MAKE, "target": 11,
        "prims": {
            "task_store": ("a task capturing the element pushes it under the lock",
                           "  e = elem(c, olds)\n  mt = b.c\n  h = spawn {\n    mt.with (xs) {\n      xs.push(e)\n    }\n  }\n  _ = h.join()\n  m.push(c)\n", {}),
            "task_capture": ("a task's captured element comes back by the join and is pushed under the lock",
                             "  e = elem(c, olds)\n  h = spawn {\n    e\n  }\n  _ = junk(2000)\n  got = h.join() ?? \"\"\n  b.c.with (xs) {\n    xs.push(got)\n  }\n  m.push(c)\n", {}),
        },
    },
    "chan": {
        "desc": "a sync.Channel(String) (its slots)",
        "import": "import std.sync", "ct": "sync.Channel(String)", "model": "Array(Int)", "make": CHAN_MAKE, "target": 11,
        "prims": {
            "send": ("a send of the element",
                     "  if !b.c.send(elem(c, olds)) {\n    puts(\"never\")\n  }\n  m.push(c)\n", {}),
            "send_task": ("a task capturing the element sends it",
                          "  e = elem(c, olds)\n  ch = b.c\n  h = spawn {\n    if !ch.send(e) {\n      puts(\"never\")\n    }\n  }\n  _ = h.join()\n  m.push(c)\n", {}),
        },
    },
}


# ---------------------------------------------------------------------------
# The threaded cells (atomic_*.av, their C half atomic.c): no container
# state or element age, but two threads meeting one of the words the
# collector's mutator paths change without a common lock: a header's flag
# bits (the remembered bit, CARD_ALL, PINNED), a large buffer's cards, a
# block's start words, the committed size, the safepoint poll's flag. Each
# program runs alone (no arguments) and prints "ok": without a race
# detector it checks its values under every collector mode
# (tests/cases/test_heap_atomic.av); under ThreadSanitizer
# (tools/san-suite.sh thread, which runs that test file) a plain access to
# one of those words beside the other thread's is a reported race, and
# that is how the planted-defect tool's atomic kind is caught.

ATOMIC_HEADER = """// Generated by tools/heap-matrix.py: change the generator, then run
// `python3 tools/heap-matrix.py --write`.
//
// A threaded cell of the heap-state matrix, {name}: {desc}.
// Run with no arguments, it prints "ok" (its values checked). Its C half is
// tests/fixtures/heap/matrix/atomic.c. Under ThreadSanitizer
// (tools/san-suite.sh thread runs tests/cases/test_heap_atomic.av, which
// runs it) two of its threads meet each of those words, so a plain access to
// one beside the other thread's atomic one is a race the tool reports.
"""

ATOMIC = {
    'atomic_partners': ("a large old buffer whose header seven tasks touch through the runtime's own entries (a barrier with no slot, a pin, the moved-references report, slot barriers, the heap's growth, the statistics) while the program's thread stores, pushes and pops: the header's flag bits, the remembered bit, the cards, the committed size, the statistics' counters",
r"""import std.process

class Node {
  next: Node?
}

struct Entry {
  name: String
  n: Int
}

lib mxa {
  fun mxa_share(xs: Array(String))
  fun mxa_share_entries(xs: Array(Entry))
  fun mxa_unshare
  fun mxa_barrier(n: Int): Int
  fun mxa_barrier_slot(n: Int, k: Int): Int
  fun mxa_pin(n: Int): Int
  fun mxa_moved(n: Int): Int
  fun mxa_stats(n: Int): Int
  fun avant_gc_collect
  fun avant_gc_collect_young
}

fn junk(n: Int): Int {
  t = 0
  for i in 0..n {
    x = Node.new()
    if _ = x.next {
      t += 2
    } else {
      t += 1
    }
  }
  t
}

// A task that touches the shared buffer's header ROUNDS times as another
// thread's runtime would: WHICH 0 a barrier with no slot (the carded
// path: CARD_ALL by an atomic or, the remembered bit's test and set), 1 a
// pin and its unpin (PINNED set and cleared under the world lock, beside
// this thread's lock-free reads), 2 the moved-references report (the
// flags read, CARD_ALL set), 3 and 5 slot barriers into one span of
// cards (two threads marking the same card), 4 the heap's growth (new
// chunks committed while the slot barriers read the committed size), 6
// the program's statistics read (the allocated bytes and the heap's peak,
// which the other threads' allocations change).
fn partner(which: Int, rounds: Int): JoinHandle(Int) {
  spawn {
    t = 0
    big: Array(String) = []
    for r in 0..rounds {
      if which == 0 {
        t += mxa.mxa_barrier(64)
      } else if which == 1 {
        t += mxa.mxa_pin(16)
      } else if which == 2 {
        t += mxa.mxa_moved(16)
      } else if which == 3 || which == 5 {
        t += mxa.mxa_barrier_slot(16, 3000 + r % 64)
      } else if which == 6 {
        t += mxa.mxa_stats(32)
        continue
      } else {
        // The heap grows meanwhile: new chunks are committed and TLABs
        // settle while the other tasks' slot barriers read the committed
        // size and stats readers observe the rising peak and allocated bytes.
        if r % 4 == 0 {
          big.push("g${r}".repeat(8192))
        }
        t += big.size + junk(48)
        continue
      }
      t += junk(8)
    }
    t
  }
}

// The program's own thread stores into, pushes onto and pops from its
// array (whose buffer is large and old, so it never moves) while seven
// tasks touch the same buffer's header: the runtime's element store, the
// generated push and pop (the buffer's flags read inline), then an array
// of structs (the generated barrier before each element and field store).
fn run {
  n = 2000
  xs: Array(String) = []
  xs.reserve(n + 4096)
  m: Array(Int) = []
  for i in 0..n {
    xs.push("e${i}")
    m.push(i)
  }
  mxa.avant_gc_collect()
  mxa.avant_gc_collect()
  mxa.mxa_share(xs)
  rounds = 4000
  hs: Array(JoinHandle(Int)) = []
  for w in 0..7 {
    hs.push(partner(w, rounds / 4))
  }
  for r in 0..rounds {
    j = (r * 7) % n
    xs[j] = "v${r}"
    m[j] = 100000 + r
    xs.push("p${r}")
    if p = xs.pop() {
      if p != "p${r}" {
        puts("bad pop")
      }
    }
    if r % 256 == 0 {
      mxa.avant_gc_collect_young()
    }
  }
  t = 0
  for h in hs {
    t += h.join() ?? 0
  }
  mxa.mxa_unshare()
  // The same with an element buffer of structs holding a reference: the
  // generated code's own barrier on each element store.
  es: Array(Entry) = []
  es.reserve(n + 1024)
  for i in 0..n {
    es.push(Entry { name: "e${i}", n: i })
  }
  mxa.avant_gc_collect()
  mxa.avant_gc_collect()
  mxa.mxa_share_entries(es)
  hs2: Array(JoinHandle(Int)) = []
  for w in 0..7 {
    hs2.push(partner(w, rounds / 4))
  }
  for r in 0..rounds {
    j = (r * 7) % n
    es[j] = Entry { name: "v${r}", n: j }
    es[j].name = "w${r}"
    if r % 256 == 0 {
      mxa.avant_gc_collect_young()
    }
  }
  for h in hs2 {
    t += h.join() ?? 0
  }
  mxa.mxa_unshare()
  bad = 0
  for i in 0..n {
    if es[i].n != i || es[i].name.size < 2 {
      bad += 1
    }
  }
  for i in 0..n {
    want = "e${i}"
    if m[i] >= 100000 {
      want = "v${m[i] - 100000}"
    }
    if xs[i] != want {
      bad += 1
    }
  }
  if bad == 0 && t > 0 {
    puts("ok")
  } else {
    puts("bad ${bad}")
  }
}
"""),
    'atomic_parallel': ("the results of .parallel bodies stored into one buffer from several threads, small and large, of structs and of Strings: the holder's flag bits, the remembered bit, the cards, the safepoint poll",
r"""import std.process

class Node {
  next: Node?
}

struct Entry {
  name: String
  n: Int
}

lib mxa {
  fun avant_gc_collect_young
}

fn junk(n: Int): Int {
  t = 0
  for i in 0..n {
    x = Node.new()
    if _ = x.next {
      t += 2
    } else {
      t += 1
    }
  }
  t
}

fn idx(n: Int): Array(Int) {
  xs: Array(Int) = []
  for i in 0..n {
    xs.push(i)
  }
  xs
}

// The bodies of a .parallel store their results into one buffer from
// several threads at once, with young collections among them, so the
// buffer is old when most stores come: small (each store's barrier on the
// whole buffer, the remembered bit set by one thread and read by the
// others) and large (the cards of one buffer marked by several threads),
// of structs holding a reference (the generated barrier) and of Strings
// (the runtime's element store).
fn run {
  bad = 0
  for round in 0..3 {
    for n in [48, 1500] {
      is = idx(n)
      es = is.parallel((i) {
        if junk(4) == 0 {
          puts("never")
        }
        if i % 97 == 0 {
          mxa.avant_gc_collect_young()
        }
        Entry { name: "e${i}", n: i }
      })
      ss = is.parallel((i) {
        if junk(4) == 0 {
          puts("never")
        }
        if i % 89 == 0 {
          mxa.avant_gc_collect_young()
        }
        "s${i}"
      })
      for i in 0..n {
        if es[i].n != i || es[i].name != "e${i}" || ss[i] != "s${i}" {
          bad += 1
        }
      }
    }
  }
  if bad == 0 {
    puts("ok")
  } else {
    puts("bad ${bad}")
  }
}
"""),
    'atomic_starts': ("a task that looks an object's start bit up (a pin, a barrier on its address) while the thread that made it allocates beside it, in a young hole, past a line (the overflow block) and in the mature space: a block's start words",
r"""import std.process
import std.sync

class Node {
  next: Node?
  k: Int
}

lib mxa {
  fun mxa_barrier_at(s: String, n: Int): Int
  fun avant_alloc_in_mature(on: Int32)
}

// A text of N bytes, made by the runtime.
fn text(c: String, n: Int): String {
  c.repeat(n)
}

// One round: S is made, a task looks its start bit up (a pin, a barrier
// on its address) while this thread allocates right after it, in the
// same block: objects of the inline sequence and of the runtime's
// allocation. PHASE 1 makes them past a line (the overflow block), 2 in
// the mature space.
fn round(r: Int, phase: Int): Int {
  n = 2 + r % 5
  if phase == 1 {
    n = 300 + r % 64
  }
  if phase == 2 {
    mxa.avant_alloc_in_mature(1)
  }
  s = text("s", n)
  h = spawn {
    t = 0
    for k in 0..16 {
      pin(s) {
        t += s.size
      }
      t += mxa.mxa_barrier_at(s, 4)
    }
    t
  }
  keep: Array(Node) = []
  texts: Array(String) = []
  for k in 0..10 {
    nd = Node.new()
    nd.k = k
    keep.push(nd)
    texts.push(text("u", n + k))
  }
  if phase == 2 {
    mxa.avant_alloc_in_mature(0)
  }
  got = h.join() ?? 0
  bad = 0
  for k in 0..10 {
    if keep[k].k != k || texts[k] != text("u", n + k) {
      bad += 1
    }
  }
  if got != 16 * (n + 4) {
    bad += 1
  }
  bad
}

// Texts streamed to a task, each looked up there (a pin, a barrier on its
// address) while this thread makes the next one in the same block: when
// MATURE is false they follow each other in the overflow block; when true
// they allocate through the mature bump allocator (bump_take).
fn stream(r: Int, mature: Bool): Int {
  ch = sync.Channel(String).new(64)
  h = spawn {
    t = 0
    for k in 0..40 {
      if x = ch.recv() {
        pin(x) {
          t += x.size
        }
        t += mxa.mxa_barrier_at(x, 4)
      }
    }
    t
  }
  want = 0
  if mature {
    mxa.avant_alloc_in_mature(1)
  }
  for k in 0..40 {
    sz = if mature { 32 + (r + k) % 16 } else { 300 + (r + k) % 16 }
    x = text("o", sz)
    want += x.size + 4
    if !ch.send(x) {
      puts("never")
    }
  }
  if mature {
    mxa.avant_alloc_in_mature(0)
  }
  got = h.join() ?? 0
  if got != want {
    return 1
  }
  0
}

fn run {
  bad = 0
  for phase in 0..3 {
    for r in 0..120 {
      bad += round(r, phase)
    }
  }
  for r in 0..60 {
    bad += stream(r, false)
  }
  for r in 0..60 {
    bad += stream(r, true)
  }
  if bad == 0 {
    puts("ok")
  } else {
    puts("bad ${bad}")
  }
}
"""),
}


# ---------------------------------------------------------------------------
# The lock-wait cells (waits_*.av): a runtime call that is not a collecting
# call but waits for the world lock (gc_lock waits natively, so another
# thread may collect meanwhile) must keep everything but a large object
# through a handle across that wait. One thread never waits, so the stress
# mode collects once in such a wait itself (avant_gc_large_trim), and these
# programs reach the calls that have one with objects a collection there
# moves or frees: a large Buf's text taken while its header is young (a
# stale header is written after the move, which only the verifier's held
# lines see: the programs run under AVANT_GC_STRESS=1 with AVANT_GC_VERIFY=1
# too), a parsed document whose pool is rooted by the runtime until the
# Json value takes it. tests/cases/test_heap_waits.av runs them.

WAITS_HEADER = """// Generated by tools/heap-matrix.py: change the generator, then run
// `python3 tools/heap-matrix.py --write`.
//
// A lock-wait cell of the heap-state matrix, {name}: {desc}.
// Run with no arguments, it prints "ok" (its values checked);
// tests/cases/test_heap_waits.av runs it under the stress mode, where the
// world lock's wait in the call collects once, alone, with the verifier and
// with objects kept young for 16 collections.
"""

WAITS = {
    'waits_buf_take': ("a Buf of more than a large object's bytes made where nothing collects, its text taken as its last use (the storage trimmed under the world lock, the Buf a handle across the wait)",
r"""import std.process

lib rgn {
  fun avant_gc_defer_enter
  fun avant_gc_defer_leave
}

// A Buf of more than a large object's bytes made where nothing collects
// (so its header is young, with no collection since its birth), its text
// taken as the Buf's last use: the take trims the storage under the world
// lock, whose wait may let another thread collect.
fn taken(r: Int): String {
  rgn.avant_gc_defer_enter()
  b = Buf.new(16384)
  for i in 0..9000 {
    b.push_byte(97 + (i + r) % 26)
  }
  rgn.avant_gc_defer_leave()
  b.to_s()
}

fn run {
  bad = 0
  keep: Array(String) = []
  for r in 0..12 {
    s = taken(r)
    keep.push(s)
    filler: Array(String) = []
    for k in 0..50 {
      filler.push("f${k}")
    }
  }
  for r in 0..12 {
    s = keep[r]
    if s.size != 9000 || s.bytes[0] != 97 + r % 26 || s.bytes[8999] != 97 + (8999 + r) % 26 {
      bad += 1
    }
  }
  if bad == 0 {
    puts("ok")
  } else {
    puts("bad ${bad}")
  }
}
"""),
    'waits_json_pool': ('a document parsed into a fresh pool whose unused tail the parse gives back under the world lock, the pool a runtime root until the Json value takes it',
r"""import std.json
import std.process

// A document parsed into a fresh pool (a young large object, rooted by the
// runtime until the Json value takes it), whose unused tail the parse
// gives back under the world lock: that lock's wait may let another thread
// collect before the value holds the pool.
fn doc_text(r: Int): String {
  parts: Array(String) = []
  for i in 0..400 {
    parts.push("\"k${i}\": \"value ${r} ${i}\"")
  }
  "{" + parts.join(", ") + "}"
}

fn run {
  bad = 0
  for r in 0..3 {
    if doc = json.Json.parse(doc_text(r)) {
      filler: Array(String) = []
      for k in 0..50 {
        filler.push("f${k}")
      }
      for i in 0..400 {
        if (doc.str("k${i}") ?? "?") != "value ${r} ${i}" {
          bad += 1
        }
      }
    } else {
      bad += 100
    }
  }
  if bad == 0 {
    puts("ok")
  } else {
    puts("bad ${bad}")
  }
}
"""),
}


def cells():
    """Yield (name, kind, prim, state, age) for every cell, and the left-out
    cells as (name, kind, prim, state, age, reason)."""
    out, na = [], []
    for kn, k in KINDS.items():
        for pn in k["prims"]:
            for s in STATES:
                for a in AGES:
                    name = f"{kn}_{pn}__{s}__{a}"
                    if s in ("large", "mature_large") and k.get("no_large"):
                        na.append((name, kn, pn, s, a, "the container is no buffer: a class instance or a Buf object is never large"))
                        continue
                    out.append((name, kn, pn, s, a))
    return out, na


def program(kn, pn):
    k = KINDS[kn]
    pdesc, body, opts = k["prims"][pn]
    name = f"{kn}_{pn}"
    text = HEADER.format(name=name, pdesc=f"{pdesc}, into {k['desc']}")
    text += "import std.process\n"
    if k.get("import"):
        text += k["import"] + "\n"
    if k.get("decl"):
        text += k["decl"]
    common = COMMON.replace("CT", k["ct"]).replace("TARGET", str(k["target"]))
    text += common + "\n"
    if kn == "hold":
        text += hold_make(opts["read"]) + "\n"
    else:
        mk = k["make"]
        mk = mk.replace("RESERVE", "  xs.reserve(n + 64)\n" if opts.get("reserve") else "")
        text += mk + "\n"
    text += f"fn op(b: Box, m: {k['model']}, r: Int, olds: Array(String), y: Bool) {{\n  c = ecode(r, y)\n" + body + "}\n"
    for st in STATES:
        n = "2000" if st in ("large", "mature_large") else "16"
        text += f"\nfn reach_{st}(st: Bool): Box {{\n" + REACH[st].replace("make(N)", f"make({n})") + "}\n"
    disp = ""
    for st in STATES[:-1]:
        disp += f"  if state == \"{st}\" {{\n    return reach_{st}(st)\n  }}\n"
    disp += f"  reach_{STATES[-1]}(st)\n"
    text += MAIN.replace("DISPATCH", disp)
    # One blank line between declarations, as `avant format` writes them
    # (a kind's own declarations end with one already).
    while "\n\n\n" in text:
        text = text.replace("\n\n\n", "\n\n")
    return name, text


def generate():
    files = {}
    for kn, k in KINDS.items():
        for pn in k["prims"]:
            name, text = program(kn, pn)
            files[name + ".av"] = text
    for name, (desc, text) in ATOMIC.items():
        files[name + ".av"] = ATOMIC_HEADER.format(name=name, desc=desc) + text
    for name, (desc, text) in WAITS.items():
        files[name + ".av"] = WAITS_HEADER.format(name=name, desc=desc) + text
    return files


MODES = {
    "plain": [],
    "verify": ["AVANT_GC_VERIFY=1"],
    "stress": ["AVANT_GC_STRESS=1"],
    "young": ["AVANT_YOUNG_MB=1"],
    "nursery": ["AVANT_NURSERY=0"],
    # The stress mode with every small object kept young, and so moved at
    # every collection, through its first HEAP_MATRIX_STRESS_AGE
    # collections (default 16): a handle a runtime call lacks meets a
    # moving argument even when the argument was made well before the call.
    "age": ["AVANT_GC_STRESS=1", "AVANT_GC_STRESS_AGE=" + os.environ.get("HEAP_MATRIX_STRESS_AGE", "16")],
}
GC_VARS = ("AVANT_GC_VERIFY", "AVANT_GC_STRESS", "AVANT_GC_STRESS_AGE", "AVANT_YOUNG_MB", "AVANT_NURSERY",
           "AVANT_GC_STATS", "AVANT_GC_PROOF", "AVANT_GC_STACK_REWRITE")

# The counters of AVANT_GC_STATS=1 that show a state was made by the
# collector's own policy, read from the verify run of the cells of that state.
STATE_COUNTER = {"aged": "young_here", "tenured": "young_retires"}


def stat(line, key):
    for w in line.split():
        if w.startswith(key + "="):
            try:
                return int(w.split("=", 1)[1])
            except ValueError:
                return 0
    return 0


import threading

# HEAP_MATRIX_FIRST=1: the first red run stops the others (a planted defect
# needs one red cell, not all of them); the cells not run are counted.
STOP = threading.Event()


def run_prog(job):
    import subprocess
    prog, cellnames, out, compiler, modes = job
    if STOP.is_set():
        return [(name, m, "skipped", "after the first red run") for name in cellnames for m in modes]
    exe = os.path.join(out, "bin", prog)
    src = os.path.join(OUT, prog + ".av")
    env = {k: v for k, v in os.environ.items() if k not in GC_VARS}
    res = []
    try:
        flags = os.environ.get("HEAP_MATRIX_FLAGS", "").split()
        half = ["--cc", os.path.join(OUT, "atomic.c" if prog.startswith("atomic_") else "matrix.c")]
        if prog.startswith("waits_"):
            half = []
        cp = subprocess.run([compiler, "compile", src, exe] + half + flags,
                            env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=300)
        ok = cp.returncode == 0
        detail = (cp.stdout + cp.stderr).decode("utf-8", "replace")[-2000:]
    except subprocess.TimeoutExpired:
        ok, detail = False, "compile timed out"
    if not ok:
        with open(os.path.join(out, "log", prog + ".compile"), "w") as fh:
            fh.write(detail)
        return [(name, m, "red", "compile failed") for name in cellnames for m in modes]
    for name in cellnames:
        if STOP.is_set():
            res.extend((name, m, "skipped", "after the first red run") for m in modes)
            continue
        res.extend(run_one(name, exe, env, out, modes))
    try:
        os.remove(exe)
    except OSError:
        pass
    return res


def stderr_ok(name):
    """The prefix of the stderr lines a cell's primitive writes by design
    (a trapped task's report, which the runtime writes when the trap
    happens), or None: those lines are left out of the cell's stderr test,
    every other line still makes it red."""
    kp = name.split("__")[0]
    for kn, k in KINDS.items():
        for pn, (_, _, opts) in k["prims"].items():
            if f"{kn}_{pn}" == kp:
                return opts.get("stderr_ok")
    return None


def run_one(name, exe, env, out, modes):
    import subprocess
    res = []
    log = os.path.join(out, "log", name)
    _, state, age = name.split("__")
    for m in modes:
        e = dict(env)
        for kv in MODES[m]:
            k, v = kv.split("=", 1)
            e[k] = v
        counter = STATE_COUNTER.get(state) if m == "verify" else None
        if counter:
            e["AVANT_GC_STATS"] = "1"
        try:
            rp = subprocess.run([exe, state, age], env=e, stdin=subprocess.DEVNULL, capture_output=True,
                                timeout=900 if m in ("stress", "age") else 300)
            so = rp.stdout.decode("utf-8", "replace")
            se = rp.stderr.decode("utf-8", "replace")
            code = rp.returncode
        except subprocess.TimeoutExpired as t:
            so, se, code = "", "timed out", -999
        stats = ""
        if counter:
            keep = []
            for l in se.splitlines():
                if l.startswith("avant gc: "):
                    stats = l
                else:
                    keep.append(l)
            se = "\n".join(keep)
        ok_err = stderr_ok(name)
        if ok_err:
            se = "\n".join(l for l in se.splitlines() if not l.startswith(ok_err))
        why = ""
        if code != 0:
            why = f"status {code}"
        elif so != "ok\n":
            why = "stdout " + so.strip().replace("\n", " | ")[:300]
        elif se.strip():
            why = "stderr " + se.strip().replace("\n", " | ")[:300]
        elif counter and stat(stats, counter) == 0:
            why = f"{counter}=0: the collector did not make the state"
        if why:
            with open(f"{log}.{m}", "w") as fh:
                fh.write(f"status {code}\n--- stdout\n{so[:20000]}\n--- stderr\n{se[:20000]}\n")
        res.append((name, m, "red" if why else "green", why))
        if why and os.environ.get("HEAP_MATRIX_FIRST") == "1":
            STOP.set()
            break
    return res


def run(args):
    import fnmatch
    import time
    from concurrent.futures import ThreadPoolExecutor
    if not args:
        sys.stderr.write("heap-matrix: run OUT [--modes M,M|all] [--only PATTERN]\n")
        return 2
    out = os.path.abspath(args[0])
    modes = ["verify", "stress"]
    only = []
    i = 1
    while i < len(args):
        if args[i] == "--modes" and i + 1 < len(args):
            modes = list(MODES) if args[i + 1] == "all" else args[i + 1].split(",")
            i += 2
        elif args[i] == "--only" and i + 1 < len(args):
            only.append(args[i + 1])
            i += 2
        else:
            sys.stderr.write(f"heap-matrix: unknown argument {args[i]}\n")
            return 2
    for m in modes:
        if m not in MODES:
            sys.stderr.write(f"heap-matrix: the modes are {', '.join(MODES)}\n")
            return 2
    compiler = os.environ.get("AVANT_COMPILER") or os.path.join(ROOT, "bin", "avant-c-llvm")
    jobs = int(os.environ.get("HEAP_MATRIX_JOBS") or os.environ.get("LEDGER_CPUS") or "4")
    names = [c[0] for c in cells()[0]]
    # The threaded cells, one run of each program in each mode (their
    # arguments are not read).
    names += [f"{a}__threads__all" for a in ATOMIC]
    names += [f"{a}__waits__all" for a in WAITS]
    if only:
        names = [n for n in names if any(fnmatch.fnmatch(n, p) for p in only)]
    os.makedirs(os.path.join(out, "bin"), exist_ok=True)
    os.makedirs(os.path.join(out, "log"), exist_ok=True)
    t0 = time.time()
    rows = []
    progs = {}
    for n in names:
        progs.setdefault(n.split("__")[0], []).append(n)
    with ThreadPoolExecutor(max_workers=jobs) as ex:
        for res in ex.map(run_prog, [(p, cs, out, compiler, modes) for p, cs in progs.items()]):
            rows.extend(res)
    wall = time.time() - t0
    red = [r for r in rows if r[2] == "red"]
    skipped = [r for r in rows if r[2] == "skipped"]
    with open(os.path.join(out, "results.tsv"), "w") as fh:
        for r in rows:
            fh.write("\t".join(r) + "\n")
    cells_red = sorted({r[0] for r in red})
    summary = [f"heap-matrix: {len(progs)} programs, {len(names)} cells x {len(modes)} modes ({','.join(modes)}): "
               f"{len(rows) - len(red) - len(skipped)} green, {len(red)} red, {len(cells_red)} red cells"
               + (f", {len(skipped)} not run after the first red" if skipped else "") + f"; {wall:.0f} s on {jobs} jobs"]
    for r in red:
        summary.append(f"red: {r[0]} [{r[1]}] {r[3]}")
    with open(os.path.join(out, "summary.txt"), "w") as fh:
        fh.write("\n".join(summary) + "\n")
    print("\n".join(summary[:60]))
    return 1 if red else 0


def main(argv):
    if len(argv) >= 2 and argv[1] == "run":
        return run(argv[2:])
    if len(argv) != 2 or argv[1] not in ("--write", "--check", "--list", "--na", "--stderr-ok", "--atomic", "--waits"):
        sys.stderr.write(__doc__)
        return 2
    mode = argv[1]
    if mode == "--list":
        out, _ = cells()
        for c in out:
            print(" ".join(c))
        return 0
    if mode == "--waits":
        # the lock-wait cells' programs (tests/cases/test_heap_waits.av)
        for name in WAITS:
            print(name)
        return 0
    if mode == "--atomic":
        # the threaded cells' programs (tests/cases/test_heap_atomic.av)
        for name in ATOMIC:
            print(name)
        return 0
    if mode == "--stderr-ok":
        # PROGRAM<TAB>PREFIX for each primitive whose program writes stderr
        # lines by design (tests/cases/test_heap_matrix.av reads it)
        for kn, k in KINDS.items():
            for pn, (_, _, opts) in k["prims"].items():
                if opts.get("stderr_ok"):
                    print(f"{kn}_{pn}\t{opts['stderr_ok']}")
        return 0
    if mode == "--na":
        _, na = cells()
        for c in na:
            print(" ".join(c[:5]) + " :: " + c[5])
        return 0
    files = generate()
    have = {f for f in os.listdir(OUT) if f.endswith(".av")} if os.path.isdir(OUT) else set()
    if mode == "--write":
        os.makedirs(OUT, exist_ok=True)
        for f in have - set(files):
            os.remove(os.path.join(OUT, f))
        for f, text in files.items():
            p = os.path.join(OUT, f)
            old = open(p).read() if os.path.exists(p) else None
            if old != text:
                with open(p, "w") as fh:
                    fh.write(text)
        print(f"heap-matrix: {len(files)} programs written to tests/fixtures/heap/matrix/")
        return 0
    bad = 0
    for f in sorted(set(files) | have):
        p = os.path.join(OUT, f)
        if f not in files:
            print(f"heap-matrix: left over: {f}")
            bad += 1
        elif f not in have or open(p).read() != files[f]:
            print(f"heap-matrix: differs from the generator: {f}")
            bad += 1
    if bad:
        print("heap-matrix: run python3 tools/heap-matrix.py --write")
        return 1
    print(f"heap-matrix: {len(files)} programs, as the generator writes them")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
