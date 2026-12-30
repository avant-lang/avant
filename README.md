# Avant

Avant is a compiled, garbage-collected language aiming for Crystal's density, C's braces and speed near C and Rust. `avant` compiles short, type-inferred code ahead of time, through LLVM, to a native binary; a generational Immix collector manages memory. No borrow checker, no manual `free`, no interpreter, no exceptions.

Avant's bet is that you need not choose between productivity and speed, and its rule is to show the evidence: [Benchmarks](#benchmarks) prints the rows where Avant is behind beside those where it leads.

## A taste

<!-- check: run id=taste -->
```avant
struct Item {
  name: String
  qty: Int
  cents: Int

  fn total: Int {
    qty * cents
  }
}

struct BadLine: Error {
  message: String
}

fn parse(line: String): Item | BadLine {
  f = line.split(",")
  if f.size != 3 {
    return BadLine { message: "expected name,qty,cents: ${line}" }
  }
  qty = f[1].to_i() ?? return BadLine { message: "bad quantity: ${f[1]}" }
  cents = f[2].to_i() ?? return BadLine { message: "bad price: ${f[2]}" }
  Item { name: f[0], qty: qty, cents: cents }
}

fn main {
  items: Array(Item) = []
  for line in ["tea,2,450", "cake,one,300", "milk,3,120"] {
    item = parse(line) else e {
      puts("skipped: ${e.message}")
      continue
    }
    items.push(item)
  }
  totals = items.parallel (item) { item.total() }
  puts("${items.size} items, ${totals.sum()} cents")
}
```

<!-- check: output -->
```text
skipped: bad quantity: one
2 items, 1260 cents
```

What you just read:

- **No ceremony.** No semicolons, no parentheses around conditions, no `let`; types are written on fields, parameters and results, inferred elsewhere.
- **Errors are values.** `parse` returns `Item | BadLine`; `??` gives a fallback or leaves the function; `item = parse(line) else e { ... }` handles the failure in a block that leaves or yields a fallback value, after which `item` is the success. Nothing unwinds; an error cannot be dropped by accident.
- **Values and objects.** A `struct` is a value with methods, a `class` (not shown) a reference; you choose per type.
- **Concurrency is built in.** `.parallel` runs the block on a pool of OS threads and returns the results in input order.

A web server is seven lines:

<!-- check: compile -->
```avant
import std.http

fn main {
  if server = http.listen(8080) {
    server.get("/", (req) { http.Response.text("hello") })
    server.serve()
  }
}
```

It has keep-alive connections, one event loop per processor and WebSockets on the same port ([measured here](#http-servers)).

## Install

On Linux x86-64 with glibc 2.38 or newer (Ubuntu 24.04, Debian 13, Fedora 39, or later):

```sh
curl -fsSL https://github.com/avant-lang/avant/releases/latest/download/install.sh | bash
```

The one prerequisite is a C compiler, to link: `sudo apt install gcc libc6-dev` on Debian and Ubuntu, `sudo dnf install gcc glibc-devel` on Fedora. The installer says if it is missing and ends by compiling and running a hello program. Options, manual install and the archive's contents: [Installation in depth](#installation-in-depth).

Save this as `hello.av`:

```avant
fn main {
  puts("Hello Avant")
}
```

```sh
avant run hello.av                 # compile and run (a fast debug build)
avant compile hello.av             # build ./hello
avant compile hello.av --release   # the optimized build: use it whenever you measure
```

The two build modes are compared in [Build modes](#build-modes).

Avant is pre-1.0: the language changes between releases ([CHANGELOG](CHANGELOG.md)); what is decided but not built is in [Not built yet](#not-built-yet) and beside each feature it limits.

## Contents

**Start here:**

- [A taste](#a-taste)
- [Install](#install)

**The language**

- [Basics](#basics):
  - [entry point](#entry-point)
  - [names and scope](#names-and-scope)
  - [constants](#constants)
  - [functions](#functions)
  - [built-in types](#built-in-types)
  - [operators](#operators)
  - [equality and order](#equality-and-order)
  - [printing](#printing)
  - [line breaks](#line-breaks)
  - [comments](#comments)
- [Control flow](#control-flow):
  - [if](#if)
  - [conditions that bind](#conditions-that-bind)
  - [while](#while)
  - [for](#for)
  - [switch](#switch)
  - [defer](#defer)
- [Enums](#enums):
  - [enum shorthand (symbols)](#enum-shorthand-symbols)
  - [payload-carrying enums (ADTs)](#payload-carrying-enums-adts)
- [Nil and unions](#nil-and-unions):
  - [opening an optional](#opening-an-optional)
  - [unions](#unions)
  - [type aliases](#type-aliases)
  - [what an optional costs](#what-an-optional-costs)
- [Numbers](#numbers):
  - [integer types](#integer-types)
  - [literals](#literals)
  - [conversions](#conversions)
  - [arithmetic and overflow](#arithmetic-and-overflow)
  - [floats](#floats)
- [Strings](#strings):
  - [string literals](#string-literals)
  - [bytes, not characters](#bytes-not-characters)
  - [string operations](#string-operations)
  - [parsing numbers](#parsing-numbers)
  - [Bytes and Buf](#bytes-and-buf)
- [Arrays](#arrays):
  - [creating arrays](#creating-arrays)
  - [indexing and bounds](#indexing-and-bounds)
  - [slices](#slices)
  - [array operations](#array-operations)
  - [size limits](#size-limits)
- [Hashes](#hashes):
  - [hash operations](#hash-operations)
  - [key and value types](#key-and-value-types)
- [Sets](#sets)
- [Tuples](#tuples)
- [Structs and classes](#structs-and-classes):
  - [struct or class](#struct-or-class)
  - [structs](#structs)
  - [classes](#classes)
  - [clone](#clone)
  - [field initialization](#field-initialization)
  - [methods and self](#methods-and-self)
  - [external methods](#external-methods)
  - [type-level functions](#type-level-functions)
  - [overloads and defaults](#overloads-and-defaults)
  - [operator methods](#operator-methods)
  - [no inheritance](#no-inheritance)
- [Errors](#errors):
  - [propagate, replace, branch](#propagate-replace-branch)
  - [nothing or a failure](#nothing-or-a-failure)
  - [declaring an error](#declaring-an-error)
  - [causes](#causes)
  - [an enum as an error](#an-enum-as-an-error)
  - [errors cannot be dropped](#errors-cannot-be-dropped)
  - [reading the error itself](#reading-the-error-itself)
  - [traps](#traps)
  - [nil, error or trap](#nil-error-or-trap)
- [Function values](#function-values):
  - [lambdas](#lambdas)
  - [capture](#capture)
  - [lambdas given to builtins](#lambdas-given-to-builtins)
- [Generics](#generics):
  - [generic functions](#generic-functions)
  - [generic types](#generic-types)
- [Interfaces](#interfaces):
  - [opting in](#opting-in)
  - [bounds](#bounds)
- [Modules](#modules):
  - [import paths](#import-paths)
  - [selective imports](#selective-imports)
  - [visibility](#visibility)
  - [name clashes](#name-clashes)
- [Packages](#packages):
  - [the manifest](#the-manifest)
  - [fetch and lock](#fetch-and-lock)
  - [importing a dependency](#importing-a-dependency)
  - [updating and removing](#updating-and-removing)
  - [publishing a package](#publishing-a-package)
  - [package conflicts](#package-conflicts)
  - [C in a package](#c-in-a-package)
  - [package limits](#package-limits)
- [Concurrency](#concurrency):
  - [spawn](#spawn)
  - [when a task traps](#when-a-task-traps)
  - [parallel](#parallel)
  - [Channel and Mutex](#channel-and-mutex)
  - [choosing a tool](#choosing-a-tool)
  - [what may cross a task](#what-may-cross-a-task)
  - [the thread pool](#the-thread-pool)
- [Memory](#memory):
  - [the collector](#the-collector)
  - [what allocation costs today](#what-allocation-costs-today)
  - [collection hints](#collection-hints)
  - [collector settings](#collector-settings)
- [C interop](#c-interop):
  - [declaring C functions](#declaring-c-functions)
  - [C types](#c-types)
  - [layouts and Ptr](#layouts-and-ptr)
  - [strings in C memory](#strings-in-c-memory)
  - [callbacks](#callbacks)
  - [blocking calls](#blocking-calls)
  - [linking C code](#linking-c-code)
  - [avant bind](#avant-bind)
- [Macros](#macros):
  - [quote and splice](#quote-and-splice)
  - [the field walk](#the-field-walk)

**Library and tools**

- [Builtins](#builtins):
  - [output](#output)
  - [input](#input)
  - [files and directories](#files-and-directories)
  - [processes and environment](#processes-and-environment)
  - [time and math](#time-and-math)
- [Standard library](#standard-library):
  - [std.json](#stdjson)
  - [std.regex](#stdregex)
  - [std.http](#stdhttp)
  - [std.http_parse](#stdhttp_parse)
  - [std.tls](#stdtls)
  - [std.sqlite](#stdsqlite)
  - [std.msgpack](#stdmsgpack)
  - [std.zlib](#stdzlib)
  - [std.lz4](#stdlz4)
  - [std.base64](#stdbase64)
  - [std.net](#stdnet)
  - [std.path](#stdpath)
  - [std.log](#stdlog)
  - [std.digest](#stddigest)
  - [std.crypto](#stdcrypto)
  - [std.bits](#stdbits)
  - [std.simd](#stdsimd)
  - [std.time](#stdtime)
  - [std.random](#stdrandom)
- [Testing](#testing):
  - [running tests](#running-tests)
  - [checks](#checks)
  - [golden files](#golden-files)
  - [serial and parallel tests](#serial-and-parallel-tests)
  - [choosing by name](#choosing-by-name)
  - [test settings](#test-settings)
  - [reports](#reports)
- [Formatter](#formatter)
- [Command line](#command-line):
  - [commands](#commands)
  - [build modes](#build-modes)
  - [program arguments](#program-arguments)
  - [compile errors](#compile-errors)
  - [temporary files](#temporary-files)
  - [environment variables](#environment-variables)

**Perspective**

- [Coming from another language](#coming-from-another-language):
  - [the deliberate differences](#the-deliberate-differences)
  - [by language](#by-language)
- [Not built yet](#not-built-yet)
- [Benchmarks](#benchmarks):
  - [LangArena](#langarena)
  - [the second half (52 additional tasks)](#the-second-half-52-additional-tasks)
  - [HTTP servers](#http-servers)
  - [WebSocket servers](#websocket-servers)
  - [garbage collector](#garbage-collector)
- [Goals](#goals)

**Going deeper**

- [Installation in depth](#installation-in-depth):
  - [installer options](#installer-options)
  - [manual install](#manual-install)
  - [requirements](#requirements)
- [Contributing](#contributing)
- [License](#license)

## Basics

A program is functions, types and one `fn main`. Braces are required; no semicolons, no parentheses around conditions. Types are written `name: Type` on parameters, results and fields; locals are inferred.

```avant
fn fact(n: Int): Int {
  if n <= 1 { return 1 }
  n * fact(n - 1)
}

fn main {
  total = 0
  for i in 1..6 {
    total += fact(i)
  }
  puts("1! + ... + 5! = ${total}")   // => 1! + ... + 5! = 153
}
```

The last expression of a function is its value. `1..6` stops before 6. `${...}` interpolates.

### Entry point

The entry point is `fn main` (or `fn run`), without `pub`. It exits with status 0, or, declared `fn main: Int`, with its result, which must be in `0..255`.

<!-- check: run status=3 -->
```avant
fn main: Int {
  puts("three things went wrong")
  3
}
```

A status outside `0..255` traps (`avant runtime: exit status 256 out of range (0..255)`, status 1), never cut to its low byte.

Declared `fn main: Void | E` or `fn main: Int | E` (every `E` marked `Error`: [Errors](#errors)), a failure it returns or passes up with `?` prints `"${e}"` and a newline to stderr after all stdout, and exits with status 1.

<!-- check: run status=1 -->
```avant
class Missing: Error {
  message: String

  fn initialize(message: String) {
    self.message = message
  }
}

fn lookup(key: String): Int | Missing {
  if key == "port" {
    return 8080
  }
  Missing.new("no setting ${key}")
}

fn main: Void | Missing {
  puts(lookup("port")?)    // => 8080
  puts(lookup("host")?)    // stderr: no setting host; status 1
}
```

Command-line arguments come from `process.args()` ([Program arguments](#program-arguments)).

### Names and scope

`=` binds a new name or assigns an existing one (no `let` or `var`); locals are mutable. A name introduced in a block ends at its `}`; assigning a name of an enclosing block writes that name.

```avant
fn main {
  n = 1
  if n > 0 {
    n = 2          // assigns the outer n
    y = 3          // a new name, gone at the brace
    n += y
  }
  puts(n)          // => 5
}
```

- A declaration may state its type (`xs: Array(Int) = []`, `small: Int32 = 5`), and must when the value does not, as an empty `[]`; an argument `[]` takes its parameter's type (`count([])` with `xs: Array(Int)`).
- `name : Type` is accepted; the [formatter](#formatter) prints `name: Type`.
- `_ = expr` computes a value and drops it on purpose; `_` binds nothing and cannot be read.
- A module has no variables, so no two tasks share a global: `count = 0` at module level is a compile error; a value that never changes is a [constant](#constants).

### Constants

`const` names a module-level value that never changes; `pub const` exports it. The name is snake_case. A scalar (an integer, a `Float64`, a `Bool` or a [character literal](#literals)) made of literals, such constants and operators is computed at compile time; each use is the value written in place, typed by its place as a literal is.

```avant
const max_depth = 64
const kib = 1 << 10
const page = 4 * kib
const ratio = 0.5

fn half(n: Int32): Int32 {
  n / 2
}

fn main {
  // each use takes the type its place wants: Int32, UInt32, Float64
  puts(half(max_depth))         // => 32
  small: UInt32 = page
  puts(small)                   // => 4096
  puts(ratio * max_depth)       // => 32.0
}
```

- Overflow, division by zero or a shift outside the width is a compile error at the constant. A constant whose value does not fit its place gets the literal's error, naming it (`the constant big = 3000000000 does not fit in Int32`).
- Such constants may use each other in any order; one that refers to itself is an error.
- Such a constant may label a `switch` arm or bound a range label (`case max_depth`, `case lo..=hi`); any other name there is an error.
- A constant cannot be assigned (`max_depth = 3`, `max_depth += 1` and `for max_depth in ...` are compile errors); there is no `const` in a function. A parameter or a binding (`if v = ...`, `case n: Int`, a lambda's `(x)`) may take a constant's name in its body.
- A bare name is, in order: a local or parameter, a field of the receiver, a method of the receiver, a constant, a function. Another module's `pub const` is reached bare or as `module.name`; two constants of one name a module sees (its own included) are ambiguous: qualify it ([Name clashes](#name-clashes)).

Any other value (a `String`, an array, a hash or a `Set`, a struct or class value, a call) is computed once, before `main`, and each use reads it:

```avant
class Schema {
  pub fields: Array(String) = []

  pub fn str(name: String): Schema {
    self.fields.push(name)
    self
  }
}

const names = ["ada", "bob", "cy"]
const greeting = "hello, ${names[0]}"
const ages = ["ada": 36, "bob": 41]
const schema = Schema.new().str("body").str("title")
const port = "8080".to_i()

fn main {
  puts(greeting)              // => hello, ada
  puts(ages["bob"] ?? 0)      // => 41
  puts(schema.fields.size)    // => 2
  puts(port + 1)              // => 8081
}
```

- **The order:** the values are computed in the order they are written, a module's after those of the modules it imports. A value that reads one computed after it, in its own expression or through the functions it calls, is a compile error naming both (`the value of constant a reads the constant b through make, and b is computed after it`); one that reads itself too.
- **The cost:** a use is one load of the value from its slot, with no test that it is ready and no lock; the values cost their computation at start-up, paid only by a program that declares them. A program with only scalar constants compiles as before. The compiler tells LLVM that, after the start-up, a slot never changes, nor does an `Array`'s buffer and size or a class object's field that a constant holds directly, so a loop or a function that reads them across calls loads them once. **Outside the collector:** once a value is computed, it is frozen and copied once into a region of its own outside the collected heap, where nothing is traced, moved or freed again (a frozen value can never gain a reference to a newer object), so a collection costs the same with a 100,000-entry constant table as without it; the start-up pays the copy, about 2,000 instructions for a small constant. A program that hands a reference (an `Array`, a `Hash`, a class) to a C function keeps those fields' loads plain.
- **A failure stops the program before `main`, naming the constant.** A value whose type can fail (`"8080".to_i()` is an `Int?`, a function that returns `T | E`) is its success; a failure is `avant runtime: the constant port has no value: computed before main, its value is a failure (Nil) at main.av:3:7`. A trap while computing one says which: `avant runtime: index 3 out of bounds (size 1) in pick (main.av:1:1), computing the constant bad (main.av:6:7) before main`.
- **It never changes, at any depth.** A change written through the constant is a compile error at the use: a field or element store (`origin.x = 1`, `names[0] = "x"`, `ages["cy"] = 3`), an `Array`'s, a `Hash`'s or a `Set`'s mutator (`names.push(v)`, `ages.delete(k)`), a struct method that changes its receiver, a class method that changes what its object holds (`schema.str("x")`: `str would change the constant schema: a constant's value never changes, at any depth (change a copy: clone())`). Every `Array` and `Hash` it holds is frozen when it is computed, so a change through another path (a local or a parameter holding one of its arrays) stops the program, naming the operation: `avant runtime: push on an array a constant holds: a constant's value never changes, at any depth; change a copy (clone()) at main.av:5:6`. A copy (`names.clone()`) is a new value that changes freely.
- **What it may hold:** no `Mutex` and no `Channel` (they are for values that change), no `Buf` (use `Bytes`), no function value and no C pointer: a compile error at the declaration naming the field (`the constant h never changes, so it cannot hold a sync.Mutex(Int) (h.lock)`). A class it holds keeps its fields once made: a field of it assigned outside its `initialize`, anywhere in the program, is a compile error at the declaration naming the assignment (set the field in `initialize`, or build the value from a struct).
- **Any task reads it without a lock:** a constant is not captured by a `spawn` or `.parallel` block but read in place ([What may cross a task](#what-may-cross-a-task)), and nothing can change it.

### Functions

`fn name(params): Result { body }`; no result type means `Void`, and result types are never inferred.

- A function without parameters is declared without parentheses (`fn answer: Int`; `fn answer(): Int` is refused with that hint), a `lib` block's C function too (`fun avant_gc_collect`), and called with them (`answer()`); a bare `answer` is the function as a value.
- **Every method call takes parentheses**, argumentless and builtin ones included (`q.sum()`, `s.strip()`, `xs.sort()`, `Point.new()`), so a mutation never reads as a field. After a dot, a name without them is a field or one of the builtin read-only properties: `size` (of a `String`, `Bytes`, `Buf`, `Array` or `Hash`), `bytes` (a `String`'s bytes as `Bytes`) and `message` (of every [error](#declaring-an-error), a field or a method). `xs.sort` says `a method call takes parentheses: write sort()`; `s.size()` says `size is read without parentheses: write .size`.

```avant
fn area(w: Int, h: Int): Int {
  w * h
}

fn sign(n: Int): String {
  if n < 0 { "-" } else if n == 0 { "0" } else { "+" }
}

fn greet(name: String, times: Int = 1) {
  for i in 0..times {
    puts("hello ${name}")
  }
}

fn answer: Int {
  42
}

fn main {
  puts(area(3, 4))      // => 12
  puts(sign(-7))        // => -
  greet("Ada")          // => hello Ada
  puts(answer())        // => 42
}
```

- The last expression is the result, a final `if`/`else` or `switch` included; `return` leaves early.
- A call's unused value is dropped, at the end of a `Void` function too (an error never silently: [Errors cannot be dropped](#errors-cannot-be-dropped)). A line that computes a value without a call (`x + 1`, a name, a literal, a field read) is an error; at the end of a function with no result type the error says to declare one (`fn two { 2 }` is refused: write `fn two: Int { 2 }`). `_ = x + 1` drops a value on purpose.
- Parameters may have trailing defaults (`times: Int = 1`), named at the call after the positional arguments (`pad("ab", fill: "*")`); functions may be [overloaded](#overloads-and-defaults) and [generic](#generic-functions).
- There are no variadics; to return multiple values, return a [tuple](#tuples) or a struct.
- A function cannot take a builtin function's name (`puts`, `print`, `exit`, `panic`, `now_ms`, `sqrt`, ...): every call of that name is the builtin's, so the declaration is refused, naming the builtin. A method of that name is its type's own.

### Built-in types

| Type | What it is | More |
| --- | --- | --- |
| `Int` | 64-bit signed integer, the default for every count, size and index | [Numbers](#numbers) |
| `Int32`, `UInt32`, `UInt64` | the other integer widths | [Integer types](#integer-types) |
| `Float64` | 64-bit float | [Floats](#floats) |
| `Bool` | `true` or `false`; `!`, `&&`, `\|\|`, `==`, `!=`; `to_i` gives 1 or 0 | [Conversions](#conversions) |
| `String` | immutable bytes, normally UTF-8 | [Strings](#strings) |
| `Bytes`, `Buf` | immutable bytes; a growable byte buffer | [Bytes and Buf](#bytes-and-buf) |
| `Array(T)` | growable array | [Arrays](#arrays) |
| `Hash(K, V)` | hash table | [Hashes](#hashes) |
| `Set(T)` | a set of distinct values | [Sets](#sets) |
| `(A, B, ...)` | lightweight structural value tuple (arity 2–8) | [Tuples](#tuples) |
| `T?` | `T` or `nil` | [Nil and unions](#nil-and-unions) |
| `A \| B` | one of several types; with an `Error` member, a result that can fail | [Unions](#unions), [Errors](#errors) |
| `type Ty = A \| B` | a name for a type, a union above all | [Type aliases](#type-aliases) |
| `enum E { a, b }` | one of a fixed list of named values | [Enums](#enums) |
| `fn(T): U` | a function value | [Function values](#function-values) |
| `JoinHandle(T)` | a running task | [Spawn](#spawn) |
| `Ptr(T)` | a C pointer | [Layouts and Ptr](#layouts-and-ptr) |
| `Void`, `Nil` | "returns nothing"; the type of `nil` | |

Generic types are written with parentheses: `Array(Int)`, never `Array<Int>` or `[]Int`. Your own types are [structs and classes](#structs-and-classes).

### Operators

From loosest to tightest binding; operators on one row associate left to right.

| Operators | Meaning |
| --- | --- |
| `??` | the left value, or the right side when the left is `nil` or an error ([Opening an optional](#opening-an-optional)) |
| `\|\|` | logical or (short-circuit) |
| `&&` | logical and (short-circuit) |
| `==` `!=` | equality |
| `<` `<=` `>` `>=` | ordering |
| `\|` | bitwise or |
| `^` | bitwise xor |
| `&` | bitwise and |
| `<<` `>>` | shifts |
| `+` `-` `&+` `&-` | add, subtract; the `&` forms wrap instead of trapping |
| `*` `/` `%` `&*` | multiply, divide, remainder; wrapping multiply |
| `!x` `-x` `~x` | not, negate, bitwise not |
| `x?` `x?.name` `x.name` `x[i]` `f(x)` | postfix: [propagate a failure](#propagate-replace-branch), optional chain, member, index, call |

`&`, `^` and `|` bind tighter than comparisons: `x & 1 == 0` means `(x & 1) == 0`. Assignment is a statement: `=`, and `x op= v` for every binary operator (`+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`, `>>=`, `&+=`, `&-=`, `&*=`), which is `x = x op v` reading the place once. No `++`, no ternary (`if` is an expression), no `**`.

### Equality and order

`==` and `!=` compare two values of one type; different types, an integer and a `Float64` included, are a compile error: convert (`n.to_f() == x`, or `n == x.to_i()`, which truncates), so no precision is lost silently above 2^53. A literal takes the other side's type (`x == 2`).

- Numbers, `Bool`, `String`, `Bytes` and enums compare by value; a `Float64` by IEEE, so NaN equals nothing, itself included.
- A struct compares its fields in order, each with its own `==`, unless it defines `fn equals(other: T): Bool`, which `==` then calls (with its `fn hash`: [Key and value types](#key-and-value-types)); one with a field that has no `==` (a `Buf`, a function) has none either, and the error names the field.
- A class compares by identity (the same object) unless it defines `fn equals`.
- An array equals another when the sizes are equal and the elements are, in order.
- An optional equals another when both are `nil` or both hold equal values; it is never compared with `nil`: open it ([Opening an optional](#opening-an-optional)).
- A union or recursive type alias compares equal when both values hold the same member type and those values compare equal (provided every member type has `==`); a `Hash` compares equal when both have the same size and every key maps to an equal value (including `Hash(K, V?)`).
- A function value has no `==`.
- `!=` is always `!(a == b)`.

`<`, `<=`, `>` and `>=` order numbers and `String`s (byte by byte, a prefix first). A struct or a class that defines `fn compare(other: T): Int` (negative, zero or positive) gets `<`, `<=`, `>` and `>=` from it, and `sort`, `sorted`, `min` and `max` of its arrays use it, so its orders cannot disagree. `a.equals(b)` and `a.compare(b)` can be called as written too.

```avant
struct Point {
  x: Int
  y: Int
}

struct Version {
  major: Int
  minor: Int

  fn compare(other: Version): Int {
    if major != other.major {
      return major - other.major
    }
    minor - other.minor
  }
}

fn main {
  p = Point { x: 1, y: 2 }
  puts(p == Point { x: 1, y: 2 })        // => true
  puts([p] != [Point { x: 2, y: 1 }])     // => true
  puts("apple" < "banana")               // => true
  vs = [Version { major: 1, minor: 4 }, Version { major: 1, minor: 2 }]
  puts(vs[0] >= vs[1])                    // => true
  if v = vs.min() {
    puts("${v.major}.${v.minor}")         // => 1.2
  }
}
```

### Printing

`puts(x)`, `x.to_s()` and every [writer](#output) give exactly `"${x}"`: integers in decimal, a `Float64` as in [Floats](#floats), `true` and `false`, a `String` itself, an enum its member's name, an error its text (message and cause), a union its member; an optional is opened first. A struct, class or enum may define `fn to_s: String` to give its text (not a type marked `Error`: its text is its message).

```avant
fn size_or_word(n: Int): Int | String {
  if n < 10 {
    return n
  }
  "many"
}

struct Vec2 {
  x: Int
  y: Int

  fn to_s: String {
    "(${x}, ${y})"
  }
}

fn main {
  puts(42.to_s() + "/" + 2.5.to_s())                       // => 42/2.5
  puts("${size_or_word(3)} ${size_or_word(30)}")      // => 3 many
  puts("at ${Vec2 { x: 1, y: 2 }}")                   // => at (1, 2)
}
```

### Line breaks

A line break ends a statement. To continue an expression on the next line, end the line with an operator or an open bracket, or start the next line with `.`, `?` or an infix operator other than `+` and `-`.

```avant
fn main {
  total = 1 +
    2
  ok = total == 3
    && total > 0
  size = "avant"
    .size
  puts(total)   // => 3
  puts(ok)      // => true
  puts(size)    // => 5
}
```

A line starting with `[`, `-` or `+` always begins a new statement; an expression left dangling by that (`t = a` then a line `- b`, an unused line `[a, b]`, a line starting with `+`) is a compile error that says how to continue the line.

### Comments

`//` runs to the end of the line. There is no `/* */`.

A comment starting `// file: ` is reserved: it changes the path and line that diagnostics report (it is not an import).

## Control flow

`if`, `while`, `for` and `switch` take braces and no parentheses; `if` and `switch` are expressions.

```avant
fn classify(n: Int): String {
  if n % 15 == 0 {
    "fizzbuzz"
  } else if n % 5 == 0 {
    "buzz"
  } else if n % 3 == 0 {
    "fizz"
  } else {
    "${n}"
  }
}

fn main {
  for i in 9..16 {
    puts(classify(i))
  }
}
```

<!-- check: output -->
```text
fizz
buzz
11
fizz
13
14
fizzbuzz
```

### If

An `if` with an `else` is an expression: each branch ends in a value of one type, or leaves (`return`, `break`, `continue`).

```avant
fn main {
  n = 12
  label = if n > 10 { "big" } else { "small" }
  puts(label)   // => big
}
```

A final `if`/`else` is the function's value (`classify` above); an `if` without `else` is a statement. Conditions are `Bool`, with no truthiness: `if n` on an `Int` is a compile error. A struct literal in a condition needs parentheses: `if p == (Point { x: 1, y: 2 }) { ... }`.

### Conditions that bind

`if v = expr { ... }` runs the block when `expr` gives a value (not `nil`, not an error), named `v` in it.

```avant
fn main {
  ports = Hash(String, Int).new()
  ports["http"] = 80
  ports["https"] = 443

  if p = ports.get("http") {
    puts(p)                          // => 80
  }
  if a = ports.get("http"), b = ports.get("https"), a < b {
    puts(a + b)                      // => 523
  } else {
    puts("missing or out of order")
  }
}
```

- The bound name is new and exists only in the then-block: a name that already exists there (a local, a parameter) is a compile error, since the binding would otherwise assign it and leave the value there after the block, as a [`for`](#for) variable would; give the value a name of its own. Two conditions one after the other may bind the same name. With one binding, `else e { ... }` names the failure in the `else` ([Reading the error itself](#reading-the-error-itself)); `e` is a new name too, the `else` block's own, so a name that already exists there is a compile error, in an `if`, a `while` and an else guard (`v = f() else e { ... }`) alike.
- It is an expression like any `if`: `width = if v = cfg.get("width") { v } else { 80 }`.
- A condition may be a comma list of bindings and `Bool` tests, evaluated left to right until one fails, each name in scope for the later ones; the `else` runs when any fails and sees none of the names.
- `while` takes the same conditions ([While](#while)).

### While

```avant
fn main {
  n = 0
  while n < 3 {
    n += 1
  }
  puts(n)   // => 3
}
```

`while v = x { ... }` runs while `x`, evaluated before each iteration, gives a value, bound to `v` in the body (a new name, as in `if`):

```avant
class Node {
  value: Int
  next: Node?

  fn initialize(value: Int, next: Node?) {
    self.value = value
    self.next = next
  }
}

fn main {
  cur: Node? = Node.new(1, Node.new(2, Node.new(3, nil)))
  total = 0
  while n = cur {
    total += n.value
    cur = n.next
  }
  puts(total)   // => 6
}
```

When `x` can be an error (`T | E`), the loop must read it: `while v = x { ... } else e { ... }` runs the `else` block once, when `x` gives no value, with the failure in `e` (the error, or `nil` at the end), and then the loop ends; a `break` in the body skips it. Without the `else`, such a loop is a compile error (`this while would end silently when the value is an error`), so an error never ends a loop as quietly as the end does. A loop over an optional (`T?`) needs no `else`: its only failure is `nil`.

```avant
import std.fs

fn total(path: String): Int | IoError {
  r = fs.open(path)?
  n = 0
  while line = r.read_line() {
    n += line.size
  } else e {
    if err = e {
      return err
    }
  }
  n
}

fn main {
  _ = fs.write("t.txt", "ab\ncde\n")
  puts(total("t.txt") ?? -1)     // => 5
  puts(total("none.txt") ?? -1)  // => -1
}
```

`break` leaves the nearest loop and `continue` starts its next iteration. `while true { ... }` is the endless loop.

### For

`for` walks a range, an array, a `Hash` (`for k, v in h`), a `Set`, the bytes of `Bytes`, a `Buf` or a string, or anything with a `next` method.

```avant
fn main {
  sum = 0
  for i in 0..5 {          // 0, 1, 2, 3, 4
    sum += i
  }
  for i in 1..=3 {         // 1, 2, 3
    sum += i
  }
  for x in [10, 20] {
    sum += x
  }
  puts(sum)                // => 46
}
```

- **`..` excludes its end** (`for i in 1..n` never reaches `n`); **`..=` includes it** (`for i in 1..=n` ends with `n`, even the largest `Int`, without overflow).
- The bounds are evaluated once. The loop variable is scoped to the loop body and may safely reuse a name already in scope (the outer variable keeps its value after the loop ends). `break`, `continue` and `return` work as in `while`.
- **Over an array of structs the loop variable is the element itself**, in place: `p.x = 1`, `p.pos.x += 1` and a method that changes its receiver (`p.step()`) change the element in the array, as a *class* element's field changes its object. A copy is still a copy (`q = p`, an argument, `ys.push(p)`). While the loop runs, the array's size and order cannot change through its own name (`xs.push`, `pop`, `clear`, `reserve`, `sort` and `reverse` there are compile errors; collect the changes and apply them after the loop); a change through another name that removes the element stops the program at the variable's next use, as a bad index does, and a reorder through another name stops it at the reorder, as for a walk over plain values (below). A method call on the variable (`p.step(b)`) that may reach the array freezes it for the call ([Structs](#structs)). `p = other` replaces the element in the array, as `xs[i] = other` does. The variable cannot be captured by a lambda or a task (copy it first: `q = p`). The parameter of `each`, `any` and `all` over an array of structs is the same place.
- **Any other loop variable cannot be assigned** (it is a fresh copy at each step): `i = 5` and `x += 1` are compile errors. Store through an index (`xs[i] = v`), or use `while` for a range that skips or repeats steps.
- A walk over an array of plain values (numbers, strings, classes; `for`, `each`, `any`, `all`) reads each element when it reaches it, and reads the size again at each step: an element pushed during the walk is visited, and a `pop` or `clear` ends the walk sooner. A reorder of the walked array (`sort`, `sort_by`, `reverse`, `shuffle`, `insert`, `delete_at`, `try_delete_at`, `delete_if`) through its own name inside the walk is a compile error (the walk would read some elements twice and miss others); through another name (`ys = xs`, then `ys.sort()` in the walk of `xs`, or a function given `xs` that sorts it) it stops the program at the reorder, naming the walk (`avant runtime: sort of an array while a walk of it at main.av:4:3 runs: …`); reorder before or after the loop, or walk a copy (`xs.dup()`). The same holds for `find`, `index_of`, `min_by`, `max_by` and `delete_if`, which walk too. Where the compiler can show that nothing the body runs can reorder an array of the walked type (it reorders no array that may be one, and hands values that may hold one only to functions that reorder none, at any depth), the walk costs nothing; elsewhere it costs two runtime calls per walk, not per element.

<!-- check: trap -->
```avant
fn main {
  xs = [3, 1, 2]
  ys = xs
  for x in xs {
    ys.sort()
    puts(x)
  }
}
```

<!-- check: stderr -->
```text
avant runtime: sort of an array while a walk of it at main.av:4:3 runs: the walk reads the elements by their positions, so it would read some twice and miss others; reorder it before or after the walk, or walk a copy (dup()) at main.av:5:7
```

```avant
struct Ball {
  x: Int
  dx: Int

  fn step {
    self.x += self.dx
  }
}

fn main {
  balls = [Ball { x: 0, dx: 1 }, Ball { x: 10, dx: -2 }]
  for b in balls {
    b.step()
    b.dx *= 2
  }
  balls.each (b) { b.x += 100 }
  puts("${balls[0].x} ${balls[1].x}")   // => 101 108
  puts(balls[1].dx)                     // => -4
}
```

- A range is only a `for` form: it is not a value you can store. There is no `...`: it is refused with a message naming `..` and `..=` (in Ruby and Crystal `...` excludes its end, so a port would otherwise be off by one).
- `for k, v in h` walks a hash's keys with their values, `for k in h.keys()` its keys and `for v in h.values()` its values, in the order the keys were inserted, reading the table in place (no array is made); `for v in s` walks a `Set` the same way. What a walk allows the body to change is in [Hash operations](#hash-operations).
- A `for` loop variable or block/lambda parameter is scoped to its own loop or block and may safely reuse a name already in scope (including nested `for i in ...` loops or `for x in x`): the outer variable keeps its value untouched after the loop or block ends.
- Arrays and hashes also have `each` ([Array operations](#array-operations), [Hash operations](#hash-operations)).

**More forms.** A position beside the element, a step, bytes, and any type with `next`:

```avant
class Countdown {
  n: Int

  fn initialize(n: Int) {
    self.n = n
  }

  pub fn next: Int? {
    if self.n == 0 {
      return nil
    }
    self.n -= 1
    self.n + 1
  }
}

fn main {
  line = ""
  for i, name in ["ada", "bob"] {
    line = line + "${i}=${name};"
  }
  puts(line)                  // => 0=ada;1=bob;
  steps = 0
  for i in 0..10 by 4 {       // 0, 4, 8
    steps += i
  }
  puts(steps)                 // => 12
  back = ""
  for i in 0..3 by -1 {       // 2, 1, 0
    back = back + "${i}"
  }
  puts(back)                  // => 210
  sum = 0
  for b in "hé".bytes {       // 104, 195, 169
    sum += b
  }
  puts(sum)                   // => 468
  down = ""
  for v in Countdown.new(3) {
    down = down + "${v}"
  }
  puts(down)                  // => 321
  letters = 0
  for w in " to  be ".fields() {
    letters += w.size
  }
  puts(letters)               // => 4
}
```

- **`for i, x in xs`** gives the position, then the element, over an `Array`, `Bytes`, a `Buf` or `s.bytes`. The position is the loop's own, as the variable is: it cannot be assigned, and a `continue` moves it. A range has one variable.
- **`for i in a..b by k`** (and `a..=b by k`) visits `a`, `a + k`, `a + 2k`, … inside the range; `k` is a nonzero integer literal or a module [constant](#constants) (`by chunk`, `by -chunk`), fixed when the loop is compiled. An inclusive range ends at its last value without computing the one past it, so it may end at the largest `Int`. **A step down, `by -k`, visits the same values in reverse**: `for i in 0..n by -1` is `n - 1` down to `0`, and `for i in 0..10 by -3` is `9, 6, 3, 0` (the values of `by 3`, last first); the walk always ends at the range's start, never computes a value below it, and an empty range visits nothing.
- **Bytes:** `for b in bytes`, `for b in buf` and `for b in s.bytes` give each byte as an `Int` (`s.bytes` walks the string's own bytes, with no copy). A bare `for c in s` is refused with the two walks it may mean: the bytes (`s.bytes`) or the characters (`s.chars()`).
- **Any type with a method `next` returning `T?`** (a class, a struct or a generic class): `for v in e` is `it = e` (evaluated once), then `while v = it.next() { ... }`, a direct call, the same code as that loop written by hand; the walk ends at the first `nil`. `std.json`'s `arr()` and `members()`, `std.regex`'s `matches(text)` and a [channel](#channel-and-mutex) (by its `recv`) walk this way. `v` is a copy, as an array's plain element is: it cannot be assigned, nor a field of a struct value. A `T?` operand is opened first (`if it = v.arr() { for e in it { ... } }`). A `next` that can return an error (`T | E`, `T | E | Nil`) is refused: that walk is written `while v = it.next() { ... } else e { ... }` ([While](#while)), whose `else` reads the failure, so an error never ends it as quietly as the end does.
- **`for w in s.fields()`** scans the string and gives each field as `fields()` would, without building the array.
- A struct literal in a `for`'s range or array needs parentheses, brackets or a call around it, as in a [condition](#if): `for p in [Point { x: 1, y: 2 }]`.

### Switch

`switch` picks an arm by an integer, an [enum](#enums) member, a string or the member a [union](#unions) holds. There is no fall-through; an arm may list several values.

```avant
fn name_of(kind: Int): String {
  switch kind {
    case 0 { "eof" }
    case 1, 2 { "ident-or-int" }
    else { "other" }
  }
}

fn main {
  puts(name_of(0))   // => eof
  puts(name_of(2))   // => ident-or-int
  puts(name_of(9))   // => other
}
```

Over an enum:

```avant
enum Tok { eof, name, number }

fn describe(t: Tok): String {
  switch t {
    case eof { "end of file" }
    case name, number { "text" }
  }
}

fn main {
  puts(describe(Tok.number))   // => text
}
```

A label may be an integer range, as in `for` (`lo..hi`, `lo..=hi`); a character literal is an integer:

```avant
fn kind(c: Int): String {
  switch c {
    case 'a'..='z', 'A'..='Z', '_' { "name" }
    case '0'..='9' { "digit" }
    case 0..=' ' { "control or space" }
    else { "other" }
  }
}

fn main {
  puts(kind('q'))    // => name
  puts(kind('7'))    // => digit
  puts(kind(' '))    // => control or space
  puts(kind('+'))    // => other
}
```

Over a `String`, the match is byte equality:

```avant
fn code(method: String): Int {
  switch method {
    case "GET", "HEAD" { 1 }
    case "POST" { 2 }
    else { 0 }
  }
}

fn main {
  puts(code("HEAD"))   // => 1
  puts(code("get"))    // => 0
}
```

Over a union, `case n: Int` binds the value as an `Int` in that arm, `case String` names a member without binding it, `case nil` names `nil`:

```avant
fn describe(x: Int | String | Nil): String {
  switch x {
    case n: Int { "the number ${n}" }
    case s: String { "the text ${s}" }
    case nil { "nothing" }
  }
}

fn main {
  puts(describe(4))        // => the number 4
  puts(describe("hi"))     // => the text hi
  puts(describe(nil))      // => nothing
}
```

| The value | Its labels |
| --- | --- |
| an integer of any width: `Int`, `Int32`, `UInt32`, `UInt64` | integer literals, character literals included, or [constants](#constants), each taking the value's type: `case 3000000000` over an `Int32` is `case label 3000000000 does not fit in Int32` |
| an enum | its members, bare: `case eof`, not `case Tok.eof` |
| a `String` | string literals, not interpolated |
| a union | its member types, with or without a binding, and `nil`; a binding is the arm's only label |
| a `Bool` | `true` and `false` (`case 1` is refused with the hint `case true`) |

- No two labels share a value (`case 5` beside `case 0..=9` is `case 5 overlaps case 0..=9`); an empty range (`case 5..5`) is an error. A range label costs two comparisons, as the `if` chain it replaces.
- Over an enum, a union (its failures too) or a `Bool`, a switch without `else` names every member (`true` and `false` for a `Bool`), as a statement and as a value, so a new member is reported at each switch that misses it (`switch over Tok does not cover name, number: name them or add else`); an `else` beside every member is refused. Over other types, a switch used as a value needs `else`; as a statement, a value no arm names does nothing.
- An arm may leave instead of giving a value (`return`, `break`, `continue`); it still counts as naming its members.
- As a statement, a switch's arms are statements, as an `if`'s: an arm's final value is dropped, unless it can be an error ([Errors cannot be dropped](#errors-cannot-be-dropped)).

### Defer

`defer { ... }` and single-expression `defer expr` run on every way out of the block that holds them: its end, `return`, `?`, `break` and `continue`. Single-expression `defer expr` (such as `defer stmt.close()` or `defer conn.close()`) implicitly discards any returned value or error while still refusing escaping `?`, `return`, `break`, or `continue`. A release written once, beside what it releases, then holds on every path:

```avant
fn total(name: String, xs: Array(Int)): Int {
  puts("open ${name}")
  defer { puts("close ${name}") }
  sum = 0
  for x in xs {
    if x < 0 {
      return -1
    }
    sum += x
  }
  sum
}

fn main {
  puts(total("a", [1, 2]))
  puts(total("b", [3, -1]))
}
```

<!-- check: output -->
```text
open a
close a
3
open b
close b
-1
```

- **Scope:** the block that holds the `defer`, as in Swift, Zig and Odin (not the whole function, as in Go). In a loop body it runs at the end of each iteration, on `continue` and on `break`, before the step to the next value; in an `if` branch or a `switch` arm, when the branch ends. A block's deferred blocks run the latest first.
- **Order:** a returned value, and the value of a block that gives one (a function's last expression, an `if` or `switch` used as a value), is computed first, then the deferred blocks run: they cannot change it (`return n` with `defer { n = 0 }` still returns the old `n`), as in Swift and Zig.
- **What it sees:** the names assigned before the `defer`, with their values when it runs. A size or a bound proven before it is checked again inside it, since the code between may change it.
- **Not on a trap or `exit`:** a trap stops the program (or the task) and `exit` ends it; neither runs deferred blocks.
- **It cannot leave its block:** `return`, `?` (and `?? return`), and a `break` or `continue` of a loop outside it are compile errors there (`return inside a deferred block: the block runs on the way out of the block around the defer and cannot leave it ...`); a loop or a lambda inside it uses them for itself. A `defer` as its block's last statement would run at once and is refused.
- **Lambdas and tasks:** a lambda is a function of its own: a `defer` in it runs when that run of the lambda ends, and a `return` in it runs only its own. A `spawn` block is the task's: the spawning function's deferred blocks do not run in the task, and the block's own run when the task's block ends.
- **Cost:** each way out holds its own copy of the deferred statements (code size), and nothing else runs; a program without `defer` compiles as before. `defer` is a keyword, so it cannot be a name. There is no `errdefer` (a deferred block for the error paths only).

## Enums

An `enum`'s values are a fixed list of lower-case names, each with a number, written or counted (the first 0, each next the previous plus one).

```avant
enum Tok {
  eof
  name
  number
}

enum Status { ok = 200, created, not_found = 404 }

fn main {
  t = Tok.name
  puts("${t}")                       // => name
  puts(t.to_i())                       // => 1
  if u = Tok.from_i(2) {
    puts(u == Tok.number)            // => true
  }
  puts(Tok.from_name("eof") ?? Tok.name)   // => eof
  puts(Status.created.to_i())          // => 201
  puts(Tok.members().size)             // => 3
}
```

- A member is written qualified, `Tok.eof`, or short, `:eof`, where an enum is expected (see [Enum shorthand (symbols)](#enum-shorthand-symbols)); a [`case` label](#switch) names it bare (`case eof`). Members are separated by commas or line breaks (a trailing comma allowed) and named in lower-case snake_case; a capital first letter is refused.
- An enum is its own type, not an `Int`: it has `==` and `!=`, no arithmetic and no `<`.

### Enum shorthand (symbols)

Where the compiler already expects a specific enum type, you can write a member with a leading colon — `:read`, `:write`, `:lax` — instead of repeating the enum's name. Avant has no untyped runtime symbol type: `:name` is strictly a shorthand for a member of the expected enum, verified at compile time.

`:name` is inferred in all of these positions:

- Function and method arguments (`open(path, on: :write)`), including named optional parameters with defaults (`on: Mode = :read`) and inline array literals (`allow([:read, :write])`).
- Struct and class fields, declared variables (`m: Mode = :read`), and array elements (`modes: Array(Mode) = [:read, :write]`).
- Return values and `switch` arm values when the enclosing return or target type is an enum.
- Comparisons with `==` and `!=` when the other side has an enum type (`t == :eof`), and the fallback side of `??`.
- Optionals and unions that contain a single enum type (`m: Mode? = :read`).

A misspelled or missing member is a compile error that lists the enum's valid members (`Mode has no member wrte; its members are read, write, append`). Where no single enum type is expected (`x = :read`, an `Int` position, an unconstrained generic parameter, or an overloaded call where two enums share the same member name), the compiler rejects it rather than guessing. Avant uses `:name` rather than `.name` because a leading `.` continues a multi-line method chain.

```avant
enum Mode { read, write, append }

fn open(path: String, on: Mode = :read): String {
  "${path} for ${on}"
}

fn main {
  puts(open("log.txt", on: :append))   // => log.txt for append
  modes: Array(Mode) = [:read, :write]
  puts(modes[1] == :write)              // => true
}
```
- What every enum has: `t.to_i()` (its number), `t.name()` (the member's exact name, as a `String`), `Tok.from_i(n)` and `Tok.from_name(s)` (a `Tok?`: `nil` when no member has that number or that exact name) and `Tok.members()` (a new `Array(Tok)` in declaration order). It prints as its name ([Printing](#printing)).
- Values are distinct and fit in `Int32`; a value may be negative (`low = -2`) or a [constant](#constants) (`ok = http_ok`; the members after it count from its value).
- An enum has no zero value: an enum field has a default (`kind: Tok = Tok.eof`) or is set in `initialize`, and `Array(Tok).new(n)` needs its value: `Array(Tok).new(n, Tok.eof)`.
- `fn` methods follow the members, with `self` the value:

```avant
enum Dir {
  north, east, south, west

  fn turn: Dir {
    switch self {
      case north { Dir.east }
      case east { Dir.south }
      case south { Dir.west }
      case west { Dir.north }
    }
  }
}

fn main {
  puts(Dir.west.turn())      // => north
}
```

- A unit-only enum takes one byte when its values fit `0..255` or `-128..127`, two within `0..65535` or `-32768..32767`, else four; crossing to C it is C's `int`. The members' names are stored only in a program that prints an enum, reads `name` or calls `from_name`.
- An enum marked `: Error` is a failure type ([An enum as an error](#an-enum-as-an-error)); one inside a `lib` block is a C enum ([avant bind](#avant-bind)).

### Payload-carrying enums (ADTs)

An `enum` variant may carry one or more typed payload values (`simple(String)`, `click(Int, Int)`), mixed freely with unit variants (`null`, `quit`) and recursive payloads wrapped in an `Array` or class (`array(Array(Reply))`). Construct unit variants as `Reply.null` (or `:null` where `Reply` is expected) and payload variants as `Reply.simple("OK")` or `Event.click(10, 20)`. Destructure variants exhaustively in `switch` with `case click(x, y) { ... }` (use `_` to skip a field, or omit `(...)` to match the tag without binding); a missing variant is a compile error unless `else` is present.

```avant
enum Event {
  quit
  click(Int, Int)
  key(String)

  pub fn describe: String {
    switch self {
      case quit { "quit" }
      case click(x, y) { "click ${x},${y}" }
      case key(k) { "key ${k}" }
    }
  }
}

fn main {
  puts(Event.click(10, 20).describe())   // => click 10,20
  puts(Event.key("a").name())            // => key
}
```

Payload-carrying enums also support `enum MyErr: Error` (with `fn message: String`), methods on `self`, `Hash(K, V)` values, derived structural `==` / `!=` (including unit shorthand `ev == :quit` and `Array.has`), derived deep `clone()`, and concurrency checking (`spawn` and `sync.Mutex` verify every variant's payload types, and freshly constructed variants or `.clone()` can enter or leave a `Mutex`). Direct infinite-size self-recursion (`enum Bad { wrap(Bad) }`) and explicit integer assignments (`= 1`) on payload enums are refused at compile time.

## Nil and unions

`T?` is a `T` or `nil`. The compiler makes you open it before use, so there is no null pointer error at run time (except a C pointer, [`Ptr(T)`](#layouts-and-ptr), whose NULL traps with a message).

```avant
fn find(names: Array(String), wanted: String): Int? {
  for i in 0..names.size {
    if names[i] == wanted { return i }
  }
  nil
}

fn main {
  names = ["ada", "bo", "cy"]
  if i = find(names, "bo") {
    puts("found at ${i}")              // => found at 1
  }
  puts(find(names, "zed") ?? -1)       // => -1
}
```

### Opening an optional

These forms open a `T?`, and a result that can fail the same way ([Errors](#errors)).

| Form | Gives | Use it when |
| --- | --- | --- |
| `x?` | the value, or returns `nil` from the current function | the caller should deal with it |
| `x ?? fallback` | the value, or `fallback` (evaluated only when needed) | there is a sensible default |
| `x ?? return`, `?? return v`, `?? break`, `?? continue` | the value, or leaves | absence ends this function or iteration, and the rest should not nest |
| `if v = x { ... } else { ... }` | `v` inside the block | absence needs its own code path |
| `x.or(fallback)` | the same as `x ?? fallback` | you prefer a method chain |
| `x.expect("why")` | the value, or stops the program printing `why` and the call's position | absence is a bug: the message says what the program assumed |

```avant
fn port_of(cfg: Hash(String, Int)): Int {
  cfg.get("port") ?? 8080
}

fn double_port(cfg: Hash(String, Int)): Int? {
  p = cfg.get("port")?        // nil here returns nil from double_port
  p * 2
}

fn main {
  cfg = Hash(String, Int).new()
  puts(port_of(cfg))                 // => 8080
  puts(double_port(cfg) ?? 0)        // => 0
  cfg["port"] = 9000
  puts(double_port(cfg) ?? 0)        // => 18000
}
```

- `x?` compiles only in a function whose result can carry the `nil` (here `Int?`); otherwise the error says what would be returned and where it cannot go.
- `x.expect("why")` traps on `nil` (`avant runtime: why at main.av:7:12`, status 1; in a spawned block it ends the task: [When a task traps](#when-a-task-traps)), its message evaluated only then. It opens only an optional, not a result that can fail.
- **Optional chaining `?.` and presence predicates**: `a?.field`, `a?.method(args)`, `a?.[i]`, and `a?.0` work on `T?` only, short-circuiting to `nil` when the receiver is `nil` and flattening nested optionals (`(T?)?` becomes `T?`). Pair with `??` for defaults (`user?.name ?? "guest"`). To test presence or absence as a `Bool` without binding the value, call `x.is_nil()` or `x.is_some()`. There is no `!` or `!!`, and no `x == nil`.

### Unions

A union is written with `|`: `Int | String`, `Item | BadLine`. `T?` is `T | Nil`, `nil` the only value of `Nil`. Parentheses group a type: `(Int | String)?` is `Int | String | Nil`, `(fn(Int): Int)?` an optional [function value](#function-values).

```avant
class Config {
  port: Int | String = 8080
}

fn main {
  c = Config.new()
  c.port = "auto"
  c.port = 9000
  puts("stored")   // => stored
}
```

The forms above open a result that can fail, `T | SomeError`; any union is taken apart with [`switch`](#switch), one arm per member:

```avant
fn size_of(v: Int | String | Array(Int)): Int {
  switch v {
    case n: Int { n }
    case s: String { s.size }
    case xs: Array(Int) { xs.size }
  }
}

fn main {
  puts(size_of(3))           // => 3
  puts(size_of("four"))      // => 4
  puts(size_of([1, 2]))      // => 2
}
```

### Type aliases

`type Name = T` names a type (the same type, not a new one), a union above all; the union's classes may hold the name in their fields, so a type can be recursive (a tree, a JSON value), and so may the union itself, inside an `Array` or a `Hash` ([below](#a-recursive-alias)).

```avant
type Expr = Num | Add

class Num {
  pub n: Int

  fn initialize(n: Int) {
    self.n = n
  }
}

class Add {
  pub left: Expr
  pub right: Expr

  fn initialize(left: Expr, right: Expr) {
    self.left = left
    self.right = right
  }
}

fn eval(e: Expr): Int {
  switch e {
    case n: Num { n.n }
    case a: Add { eval(a.left) + eval(a.right) }
  }
}

fn main {
  e: Expr = Add.new(Num.new(2), Add.new(Num.new(3), Num.new(4)))
  puts(eval(e))   // => 9
}
```

- An alias is private to its module unless `pub`, starts with a capital letter and takes no type parameters.
- An alias reaches itself only inside an `Array`'s element or a `Hash`'s value of its own union (below), or through a struct or class, as `Add` above: `type A = Int | A`, `type B = B?`, `type J = Array(J)` and two aliases naming each other are refused.
- An alias stands where a type is written (a declaration, a field, a parameter, a type argument), and where a type is used as a value when it names one type: `Rx.compile(...)`, `P { x: 1 }`, `B.new()`, `Kind.obj` for `type Rx = regex.Regex`, `type P = Point`, `type B = Box`, `type Kind = json.JsonKind` (an enum's members, `from_name` and `members` read through the alias as through the enum's own name). An alias of a union builds nothing: a value is built with its member's own name (`Num.new(2)`, not `Expr.new()`).
- A short alias suits a type a module uses often, from a `std` module above all: `type Rx = regex.Regex` and then `Rx.compile(...)`, `rs: Array(Rx)`. There is one spelling, `type Name = T`; `std` exports no alias of another module's type.
- `type` is a keyword only at the start of a declaration; elsewhere it is a usable name.

```avant
import std.regex

type Rx = regex.Regex

fn main {
  if r = Rx.compile("a+") {
    puts(r.count("caab"))   // => 1
  }
}
```

#### A recursive alias

A union may hold itself inside an `Array` or a `Hash`: a JSON-like value needs no class of its own.

```avant
type Json = Bool | Int | String | Array(Json) | Hash(String, Json)

fn text(j: Json): String {
  switch j {
    case b: Bool { "${b}" }
    case n: Int { "${n}" }
    case s: String { s }
    case xs: Array(Json) {
      parts: Array(String) = []
      for x in xs {
        parts.push(text(x))
      }
      "[${parts.join(",")}]"
    }
    case h: Hash(String, Json) {
      parts: Array(String) = []
      for k, v in h {
        parts.push("${k}:${text(v)}")
      }
      "{${parts.join(",")}}"
    }
  }
}

fn main {
  xs: Array(Json) = [1, "a", true]
  doc = Hash(String, Json).new()
  doc["xs"] = xs
  doc["n"] = 2
  puts(text(doc))   // => {xs:[1,a,true],n:2}
}
```

- The alias names itself in its own body, inside an `Array`'s element or a `Hash`'s value; the body is a union, so a value can end. It is one type by its name: a message shows `Json`, and a `pub` alias is the same type in every module that imports it.
- It is a union like any other: built from its members' values, taken apart with `switch`, and compared with `==` (comparing tag and inner value recursively). Nested array and hash literals infer their inner element or value types from the alias (`a: Json = ["x": 1, "y": [true, "s"]]`), and [`json.decode` / `json.encode`](#stdjson) read and write recursive JSON-shaped aliases directly.
- A `Hash` value may hold `nil` ([Key and value types](#key-and-value-types)), so an alias that recurses through a `Hash` may have a `Nil` member, as a JSON document's `null` does (`type AnyData = Nil | Bool | Int | String | Array(AnyData) | Hash(String, AnyData)`).
- Two aliases that reach each other (`type P = Int | Array(Q)`, `type Q = String | Array(P)`) are refused: write the members in one alias.

### What an optional costs

`T?` of a class, `String`, `Bytes`, `Array`, `Hash`, `Buf` or `Ptr(T)` is one pointer, `nil` the null pointer, wherever it is stored (`left: Node?` is 8 bytes). `(fn(Int): Int)?` is the function value's two words, `nil` a null code word. Any other union holds a small tag and one slot per non-`nil` member.

A `T?` that nothing assigned is `nil`: an optional field without a default reads as absent.

## Numbers

`Int` is 64-bit and signed on every machine. Overflow and division by zero trap instead of giving a wrong number, and nothing converts between number types silently.

<!-- check: run -->
```avant
fn main {
  ms = 1731369600000          // an Int holds milliseconds since 1970 with room to spare
  puts(ms / 1000)             // => 1731369600
  puts(7 / 2)                 // => 3
  puts(-7 % 2)                // => -1
  half = 7.0 / 2.0
  puts(half)                  // => 3.5
  puts(0.1 + 0.2)             // => 0.30000000000000004
  n = 3
  puts(n.to_f() * half)         // => 10.5
}
```

### Integer types

| Type | Size | Range | Use it for |
| --- | --- | --- | --- |
| `Int` | 64-bit signed | ±9.2 × 10^18 | everything by default: counts, sizes, indexes, time, ids |
| `Int32` | 32-bit signed | −2,147,483,648 to 2,147,483,647 | dense storage (`Array(Int32)` takes 4 bytes per element, half an `Array(Int)`); C's `int` |
| `UInt32` | 32-bit unsigned | 0 to 4,294,967,295 | dense storage; C's `unsigned int` |
| `UInt64` | 64-bit unsigned | 0 to 18,446,744,073,709,551,615 | bit patterns, hashes, C's 64-bit unsigned values |

Each type's bounds are `Int.max`, `Int.min`, `Int32.max`, `Int32.min`, `UInt32.max`, `UInt64.max` (and `UInt32.min`, `UInt64.min`, both 0), constants of that type: a test before an operation that would trap reads them (`if n > Int.max - k { ... }`).

Use `Int32` only to store many: a 32-bit counter would trap at 2.1 billion. An index, a size and a `for` range are always `Int`: with an `Int32` index write `xs[i.to_i()]` (free). Five narrower names (`Int8`, `Int16`, `UInt8`, `UInt16`, `Float32`) exist only at the C boundary ([C types](#c-types)).

### Literals

An integer literal is an `Int` unless its context gives another number type: a declared type, any parameter (generic and operators' included), a field, a result, or an operator's other operand, on either side. So does an expression of literals only (`(2 - 1) + y`, `u: UInt64 = ~0`, `(1 << 63) | u`), and a literal above `Int`'s range passed to a `UInt64` parameter. With a float `f`, `f * 2` and `2 * f` are float arithmetic.

```avant
fn half(n: Int32): Int32 {
  n / 2
}

fn main {
  x: Int32 = 40
  y = x + 2                      // 2 is an Int32 here
  z = 2 + x                      // and here
  puts(half(10) + y + z)         // => 89
  mask = 0xFF                    // hexadecimal
  bits = 0b1010_0101             // binary, with a separator
  mode = 0o755                   // octal
  top = 18446744073709551615u64  // the u64 suffix makes a UInt64
  puts(mask)                     // => 255
  puts(bits)                     // => 165
  puts(mode)                     // => 493
  puts(top)                      // => 18446744073709551615
  puts(1_000_000)                // => 1000000
  puts('A')                      // => 65
  puts('\n')                     // => 10
}
```

- `0x`, `0b` and `0o` begin hexadecimal, binary and octal literals (the prefix in lower case; `0X` also works). No other number starts with 0: `017` is a compile error that suggests `0o17` or `17`.
- `_` may stand between two digits of any literal, a float's included (`1_000.000_5`), and nowhere else: not first, last, doubled, after a prefix or before a suffix.
- A **character literal** is one byte's integer value (`'a'` is 97), typed by its context like any integer literal, with a [string's escapes](#string-literals) and `\'` for the quote. A character of more than one UTF-8 byte (`'é'`, `'\u{e9}'`) is a compile error: write it in a `String`. There is no `Char` type.
- A literal outside its type's range is a compile error wherever the type comes from (`integer literal does not fit in Int32`; above `UInt64`, `integer literal does not fit in UInt64, the widest integer type`), and so is a float literal too large for `Float64` (`1e400`). Float literals need a digit on each side of the point (`0.5`, `2.0`, `1e3`, `1.5e-7`).

### Conversions

Different number types do not mix: `x + y` with an `Int32` and an `Int`, or an `Int` and a `Float64`, is a compile error (`binary operator expects matching types, got Int32 and Int`); only literals adapt. Convert explicitly:

| To | Keep the number, or trap | Reinterpret the bits, never trap |
| --- | --- | --- |
| `Int` | `to_i` | `wrap_i` |
| `Int32` | `to_i32` | `wrap_i32` |
| `UInt32` | `to_u32` | `wrap_u32` |
| `UInt64` | `to_u64` | `wrap_u64` |
| `Float64` | `to_f` (rounds to the nearest float) | |

`to_*` gives the same number or traps (`avant runtime: to_i32 of Int 5000000000 out of range for Int32 at main.av:3:11`); `wrap_*` gives the two's-complement bits, for hashing or binary formats. A float's own 64 bits are `x.to_bits()`, a `UInt64`, and `Float64.from_bits(u)` reads them back, the same number exactly (a binary format's float64; one bitcast, no instruction). A `Bool`'s `to_i`, `to_i32`, `to_u32` and `to_u64` give 1 for `true`, 0 for `false` (`alive += cell.to_i()`).

```avant
fn main {
  big = 5000000000
  minus = -1
  puts(big.wrap_i32())        // => 705032704
  puts(minus.wrap_u32())      // => 4294967295
  puts(minus.wrap_u64())      // => 18446744073709551615
  f = 2.9
  puts(f.to_i())              // => 2
}
```

`Float64.to_i` truncates toward zero and traps on NaN, an infinity, or a value outside `Int` (`avant runtime: to_i of Float64 30000000000000000000.0 out of range for Int`). From text, `"42".to_i()` returns an optional ([Parsing numbers](#parsing-numbers)); to text, `"${n}"` or `to_s` ([Printing](#printing)), or `fmt_float(x, digits)` for fixed decimals.

### Arithmetic and overflow

An operation gives the mathematically correct value, or traps when none exists.

- `+`, `-`, `*` trap on overflow at the operands' width; `/` and `%` trap on division by zero. `abs` of the minimum value, a `sum` that overflows and a `Hash` `inc` that overflows trap the same way.
- `/` truncates toward zero and `%` takes the sign of the dividend (`-7 / 2` is `-3`, `-7 % 2` is `-1`). `MIN % -1` is `0`; only `MIN / -1` overflows.
- `&+`, `&-`, `&*` wrap on overflow. Wrapping is always spelled: an unsigned value has no unary minus (`-u` with `u: UInt64` is a compile error, as `-1u64` is); its two's complement is `0 &- u`.
- `<<` and `>>` take an amount in `0..63` for `Int` and `UInt64`, `0..31` for `Int32` and `UInt32`, an `Int` or the shifted value's type. Any other amount, negative included, traps (`avant runtime: shift amount 64 out of range for Int (0..63)`); a literal one is a compile error. `x.try_shl(n)` and `x.try_shr(n)` return `nil` for such an amount instead (`T?`).
- Integers have `abs` (not unsigned types) and `to_f`. `n.to_s(16)` writes `n` in base 16 (2 to 36, lower case, a `-` for a negative; another base traps), the counterpart of `s.to_i(16)`.
- `a.min(b)`, `a.max(b)` and `x.clamp(lo, hi)` work on every number type, both operands of one type (`clamp` traps unless `lo <= hi`); an array's `xs.min()` and `xs.max()` take no argument.
- `x.count_ones()`, `x.leading_zeros()` and `x.trailing_zeros()` count bits of the value's own width (64 for `Int` and `UInt64`, 32 for `Int32` and `UInt32`; a negative value counts its two's-complement bits), as an `Int`; of zero, the leading and trailing zeros are the width. Each is one instruction where the CPU level has it (`popcnt` from `--cpu=v2`, the default; `lzcnt` and `tzcnt` from `--cpu=v3`), a short sequence otherwise.

A check is a compare and a never-taken branch, dropped where the compiler proves it: a literal index into a literal, a loop variable under its bound, a loop whose index range is validated once on entry. What a trap prints: [Traps](#traps).

### Floats

Float arithmetic follows IEEE 754 and never traps: `1.0 / 0.0` is `inf`. Every operation is done as written, in the order written, with no reassociation and no fused multiply-add the source does not ask for, so a result's bits are the same whatever the optimization, the `--cpu` level or `--debug`, with one exception: a NaN result stays NaN, but its sign and payload are not specified (where two NaNs meet, which one's comes out follows the machine's instructions, and `x.to_bits()` of it may differ between builds). `Float64` has the math of C's library as methods, each the library's call (or its instruction) with nothing around it:

| Method | Result |
| --- | --- |
| `x.abs()`, `x.sqrt()`, `x.exp()` | absolute value, square root, e to the power `x` |
| `x.floor()`, `x.ceil()`, `x.trunc()`, `x.round()`, `x.round_even()` | rounded down, up, toward zero, to nearest half-away-from-zero (`2.5.round()` is `3.0`), and IEEE-754 half-to-even (`2.5.round_even()` is `2.0`, `3.5.round_even()` is `4.0`) |
| `x.pow(y)` | `x` to the power `y` |
| `x.ln()`, `x.log2()`, `x.log10()` | the logarithm in base e, 2, 10 (`0.0.ln()` is `-inf`, a negative's is `nan`) |
| `x.sin()`, `x.cos()`, `x.tan()` | in radians |
| `y.atan2(x)` | the angle of the point (x, y), in −π..π |
| `x.copysign(y)` | magnitude of `x` with the sign of `y` (`llvm.copysign.f64`) |
| `x.is_nan()`, `x.is_infinite()`, `x.is_finite()` | `Bool` IEEE-754 classification predicates (branchless bit checks) |
| `x.to_i()`, `x.to_bits()` | an `Int` toward zero ([Conversions](#conversions)), the 64 bits as a `UInt64` |

`Float64.pi` and `Float64.e` are the constants. The math is methods only: `sqrt(x)` is not a function (a call says to write `x.sqrt()`). The rest of C's math library (`cbrt`, `hypot`, `asin`) is a `lib` block away, with no flag ([C interop](#c-interop)).

```avant
fn main {
  puts(2.0.pow(10.0))              // => 1024.0
  puts(Float64.e.ln())             // => 1.0
  puts((Float64.pi / 2.0).sin())   // => 1.0
  puts(1.0.atan2(1.0) * 4.0)       // => 3.141592653589793
  puts((0.0 - 2.5).round())        // => -3.0
}
```

A float prints as the shortest text that reads back as the same number, with `.0` on a whole value: `0.30000000000000004`, `2.0`, `1e21`, `1.5e-7`, `-0.0`, `nan`, `inf`, `-inf`; JSON writes a finite float the same way, and a `JsonBuilder` traps on NaN and the infinities, which JSON cannot write. For fixed decimals, `fmt_float(x, digits)` returns a `String` and `buf.push_fmt_f(x, digits)` appends to a buffer; `digits` outside 0 to 64 traps.

```avant
fn main {
  x = 2.0
  puts(x.sqrt())                 // => 1.4142135623730951
  puts(fmt_float(x.sqrt(), 3))   // => 1.414
  puts(x * 3.0)                // => 6.0
}
```

## Strings

A `String` is immutable bytes, normally UTF-8. `${expr}` interpolates, `+` concatenates, and every operation that changes a string returns a new one.

```avant
fn main {
  name = "Ada"
  line = "hello ${name}, you have ${2 + 3} messages"
  puts(line)                          // => hello Ada, you have 5 messages
  puts(line.size)                     // => 30
  puts("  padded ".strip() + "!")       // => padded!
  words = "to be or not".split(" ")
  puts(words.size)                    // => 4
}
```

### String literals

- `"${expr}"` interpolates integers, floats, `Bool`s, strings, enums, [errors](#declaring-an-error) and unions of them ([Printing](#printing)). A `$` that is not followed by `{` is a dollar sign: `"it costs $5"`. The expression may hold a string that interpolates in turn: `"total: ${"${n} items"}"`.
- Escapes: `\n`, `\t`, `\r`, `\\`, `\"`, `\$`, `\0`, `\xNN` (one byte, two hex digits; may make a string that is not UTF-8) and `\u{N}` (a code point, one to six hex digits, stored as UTF-8: `"caf\u{e9}"`). Any other escape is a compile error (no `\e`: write `\x1b`).
- A raw string `r"..."` has no escapes and no interpolation: `r"C:\tmp"`.
- A multi-line string is written with triple quotes `"""..."""`. A newline immediately after the opening `"""` is skipped, and the indentation of the closing `"""` is stripped from every line automatically; `${expr}` interpolation and standard escapes work as in single-line strings.
- A byte is a [character literal](#literals), `'A'`, or its number, `65`.

#### Multi-line strings

```avant
fn main {
  banner = """
    line one
    line two
    """
  puts(banner)
}
```

<!-- check: output -->
```text
line one
line two
```

#### Interpolation and indentation in multi-line strings

```avant
fn main {
  table = "users"
  limit = 10
  sql = """
    SELECT id, name
    FROM ${table}
      WHERE active = 1
    LIMIT ${limit}
    """
  puts(sql)
}
```

<!-- check: output -->
```text
SELECT id, name
FROM users
  WHERE active = 1
LIMIT 10
```

### Bytes, not characters

`size` is the byte length ([Size limits](#size-limits)), and `s[i]` is the byte at `i` as an `Int`. UTF-8 is checked only when you ask for characters: `s.chars()` returns one `String` per code point and `s.code_points()` each code point's number, and both trap on invalid UTF-8 (`avant runtime: String.chars needs valid UTF-8`); `String.from_utf8(bytes)` returns `nil` for it. `String.from_code_point(n)` is the UTF-8 of one code point; a number outside `0..0x10FFFF`, or a surrogate (`0xD800..0xDFFF`), traps.

```avant
fn main {
  s = "né"
  puts(s.size)             // => 3
  puts(s[0])               // => 110
  puts(s.chars().size)       // => 2
  puts(s.chars()[1])         // => é
  puts(s.code_points()[1])   // => 233
  puts(String.from_code_point(8364))   // => €
}
```

A string knows its length (`size` is a read, never a scan), and a long slice shares its string's bytes instead of copying them: `s[start..stop]` of 64 bytes or more that is at least a quarter of `s` keeps `s` alive as long as the slice lives; a shorter slice is a copy.

### String operations

| Operation | Result |
| --- | --- |
| `s.size` | byte length |
| `s[i]` | the byte at `i`, an `Int`; traps outside `0 <= i < size` |
| `s.get(i)` | the byte, or `nil` outside the string (`Int?`) |
| `a + b` | a new string |
| `a == b`, `a != b` | equality by content |
| `a < b`, `<=`, `>`, `>=` | byte order, a prefix first: the order `sort`, `min` and `max` use |
| `s.split(sep)`, `s.split(sep, limit)` | `Array(String)`, empty fields kept; with a limit, at most `limit` fields, the last holding the rest (`"k=v=w".split("=", 2)` is `["k", "v=w"]`); an empty separator or a limit below 1 traps |
| `s.fields()` | split on runs of whitespace, empty fields dropped |
| `s.strip()`, `s.strip_left()`, `s.strip_right()` | whitespace trimmed |
| `s.lines()` | `Array(String)`: the lines, each ended by `\n` or `\r\n` (the ending not kept); a final ending adds no empty line, so `"a\nb\n".lines()` and `"a\r\nb".lines()` are both `["a", "b"]` and `"".lines()` is `[]`; a `\r` alone ends no line |
| `s.chars()` | `Array(String)`, one per code point |
| `s.code_points()` | `Array(Int)`, each code point's number |
| `s.bytes` | the same bytes as [`Bytes`](#bytes-and-buf); `for b in s.bytes` walks them without a copy |
| `s.to_i()`, `s.to_u64()`, `s.to_f()` | [parsed numbers](#parsing-numbers), optional |
| `s[a..b]`, `s[a..]`, `s[..b]`, `s[a..=b]` | a [slice](#slices): the bytes `a` up to `b` (`..=` includes `b`), a new `String` |
| `s.slice(a, b)`, `s.slice(a)`, `s.try_slice(...)` | the same slices as calls; `try_slice` gives `nil` where the slice would trap |
| `s.is_empty()` | `s.size == 0` |
| `s.contains(p)` | `Bool`: whether `p` occurs in `s` |
| `s.index_of(p)`, `s.index_of(p, from)`, `s.find(p)`, `s.find(p, from)` | `Int?`: the first position of `p`, searching `s[from..]` (positions still counted from the start of `s`); a `from` outside `0..size` traps as that slice does |
| `s.last_index_of(p)` | `Int?`: the last position of `p` |
| `s.starts_with(p)`, `s.ends_with(p)` | `Bool` |
| `s.count(p)` | how many times `p` occurs, without overlapping (`"aaaa".count("aa")` is 2); an empty `p` traps |
| `s.replace(from, to)` | a new string with every `from`, left to right and without overlapping, replaced by `to`; an empty `from` traps |
| `s.repeat(n)` | `n` copies of `s`; a negative `n` traps |
| `s.pad_left(width)`, `s.pad_right(width)`, `s.pad_left(width, '0')` | `s` with spaces (or the byte given) added before or after it up to `width` bytes; `s` itself when it is that long already |
| `s.delete_prefix(p)`, `s.delete_suffix(p)` | `s` without `p` at its start or its end (`"/users/".delete_suffix("/")` is `"/users"`); `s` unchanged when it does not start or end with `p` |
| `s.to_ascii_lower()`, `s.to_ascii_upper()`, `s.to_lower()`, `s.to_upper()` | a string with the ASCII letters `A`–`Z` (or `a`–`z`) changed to the other case; every other byte, UTF-8 included, is kept, so the size never changes (`"Straße".to_ascii_upper()` is `"STRAßE"`) |
| `s.eq_ignore_ascii_case(t)` | `Bool`: `s == t` with ASCII letters compared without their case (`"Content-Type".eq_ignore_ascii_case("content-type")`); `t` a `String`, `Bytes` or `Buf` |
| `xs.join(sep)` | the strings of an `Array(String)` with `sep` between them |
| `a += b` | `a = a + b`: a new string (to build a long text piece by piece, a [`Buf`](#bytes-and-buf) copies less) |
| `chr(b)` | a one-byte string; `b` must be in `0..255` |
| `embed_bytes("path")` | embeds a regular file at compile time (resolved relative to the calling source file) as a zero-allocation `Bytes` constant |
| `embed_string("path")` | embeds a regular UTF-8 file at compile time (validated as UTF-8, resolved relative to the calling source file) as a zero-allocation `String` constant |
| `repeat_byte(b, n)` | `n` copies of the byte `b` |
| `String.from_utf8(bytes)` | `String?`: `nil` when the bytes are not valid UTF-8 |
| `s.is_utf8()` | whether the string's bytes are valid UTF-8 |
| `String.from_code_point(n)` | the UTF-8 of one code point; traps outside `0..0x10FFFF` and on a surrogate |

The pattern `p` of `contains`, `index_of`, `last_index_of`, `starts_with`, `ends_with` and `count` is a `String`, `Bytes`, `Buf` or one byte, an `Int` as `s[i]` gives (`'/'`, or its number; outside `0..255` it traps); the same methods search `Bytes` and `Buf`. A search reads the bytes in place, a slice's included, and allocates nothing; `index_of` with a start walks every match without slicing:

```avant
fn main {
  path = "/api/v1/users/"
  puts(path.contains("v1"))                    // => true
  puts(path.index_of('/', 1) ?? -1)            // => 4
  puts(path.last_index_of('/') ?? -1)          // => 13
  puts(path.ends_with("/"))                    // => true
  puts(path.count('/'))                        // => 4
  puts(path.replace("/", "."))                 // => .api.v1.users.
  puts(path.split("/", 3)[2])                  // => v1/users/
  puts(["a", "b", "c"].join(", "))             // => a, b, c
  puts("7".pad_left(3, '0'))                   // => 007
  puts(path.delete_suffix("/"))                // => /api/v1/users
  puts("Host".eq_ignore_ascii_case("HOST"))    // => true
  puts("a\r\nb\n".lines().size)                // => 2
  at = 0
  while i = path.index_of('/', at) {
    at = i + 1
  }
  puts(at)                                     // => 14
}
```

Case conversion and its comparison change ASCII letters only (HTTP's header names and most identifiers are ASCII by their specifications); Avant has no Unicode case rule. [`std.regex`](#stdregex) matches patterns.

### Parsing numbers

`s.to_i()`, `s.to_u64()` and `s.to_f()` read the *whole* string as a number and return `Int?`, `UInt64?` and `Float64?`; anything else is `nil`.

```avant
fn main {
  puts("42".to_i() ?? 0)          // => 42
  puts("-17".to_i() ?? 0)         // => -17
  puts("12abc".to_i() ?? -1)      // => -1
  puts(" 42".to_i() ?? -1)        // => -1
  puts("ff".to_i(16) ?? -1)     // => 255
  puts("2.5".to_f() ?? 0.0)       // => 2.5
  puts("1e3".to_f() ?? 0.0)       // => 1000.0
}
```

- An integer is an optional sign and digits within the type's range, nothing else: `"0x1F"`, `" 42"` and `"9223372036854775808"` (one past `Int`) are `nil`.
- `s.to_i(base)` and `s.to_u64(base)` take a base from 2 to 36, with letters in either case.
- A float has the shape of a float literal (`-2.5`, `1e3`, `1.5E-7`) and a finite value: `"nan"`, `"inf"`, `"1e999"`, `".5"` and `"1."` are `nil`.
- `str_to_f_slice(s, start, stop)` parses a slice the same way without building the substring.
- No parse traps on its own and none has a non-optional twin: each call says what a non-number means, `?? 0.0` when a default is right, `?? panic("not a number: ${s}")` when it is a bug ([Traps](#traps)), even in a hot loop.

### Bytes and Buf

`Bytes` is immutable binary data; `Buf` is a growable byte buffer, to build text or a payload without a new string per piece.

```avant
fn main {
  out = Buf.new()
  for i in 1..4 {
    out.push_str("item ${i}")       // written straight into out
    out.push_byte(10)               // a newline
  }
  text = out.to_s()
  puts(text.size)                   // => 21

  raw = "héllo".bytes
  puts(raw.size)                    // => 6
  puts(raw.slice(0, 1) == "h".bytes)   // => true
  puts(String.from_utf8(raw) ?? "not text")   // => héllo
}
```

| Type | Mutable | Holds | Use it for |
| --- | --- | --- | --- |
| `String` | no | bytes, normally UTF-8 | text |
| `Bytes` | no | any bytes | binary data: payloads, hashing, compression |
| `Buf` | yes, grows | any bytes | building text or binary output piece by piece |
| `Array(Int)` | yes, grows | 8 bytes per element | numbers. Not byte data: a byte table in an array costs eight times a `Buf` |

| `Bytes` operation | Result |
| --- | --- |
| `b.size`, `b[i]`, `b.get(i)` | as for `String` |
| `b[a..b]`, `b[a..]`, `b[..b]`, `b.slice(start, stop)`, `b.slice(start)`, `b.try_slice(...)` | a new `Bytes`, as a [slice](#slices) of a `String` |
| `b.is_empty()` | `b.size == 0` |
| `b.contains(p)`, `b.index_of(p)`, `b.index_of(p, from)`, `b.find(p)`, `b.find(p, from)`, `b.last_index_of(p)`, `b.starts_with(p)`, `b.ends_with(p)`, `b.count(p)` | as for [`String`](#string-operations), `p` a `String`, `Bytes`, `Buf` or one byte |
| `b.eq_ignore_ascii_case(t)` | as for `String`, `t` a `String`, `Bytes` or `Buf` |
| `b.split(sep)`, `b.split(sep, limit)` | `Array(Bytes)`, as `String.split`, `sep` `Bytes` or a `String` |
| `b.strip()`, `b.strip_left()`, `b.strip_right()` | ASCII whitespace trimmed, a `Bytes` |
| `a == b` | equality by content |
| `b.chars()` | as `String.chars` |
| `b.to_buf()` | a `Buf` holding a copy |
| `b.to_s()` | the same bytes as a `String`, unchecked and without a copy, as `buf.to_s()`; `String.from_utf8(b)` checks them |
| `b.to_hex()`, `b.from_hex()` | two lower-case hexadecimal digits a byte as a `String`; and back, `Bytes?`, reading either case, `nil` for an odd count or any other character (`"6869".bytes.from_hex()`) |
| `b.read_u16_{le,be}(off)`, `read_u32_{le,be}(off)`, `read_i32_{le,be}(off)`, `read_u64_{le,be}(off)`, `read_i64_{le,be}(off)`, `read_f64_{le,be}(off)` | bounds-checked unaligned binary word reads at byte offset `off` (inlined in LLVM for flat `Bytes`) |

| `Buf` operation | Result |
| --- | --- |
| `Buf.new()`, `Buf.new(capacity)` | an empty buffer |
| `Buf.new(n, byte)` | `n` bytes, each `byte` (`Buf.new(n, 0)` is `n` zero bytes, writable by `buf[i] = x`; a negative `n` or a `byte` outside `0..255` traps) |
| `push_str(s)`, `push_bytes(b)`, `push_byte(n)` | append a `String`, `Bytes` or another `Buf` (either name takes each), or one byte (`0..255`, else a trap) |
| `push_int(n)`, `push_float(f)` | format an `Int` or `Float64` directly into the `Buf` without allocating an intermediate `String` |
| `push_slice(s, start, stop)` | append part of a `String` or `Bytes` without building a substring |
| `append_within(src, len)` | append `len` bytes starting at `src` inside the same buffer (supports overlapping back-references) |
| `write_u32_le(off, v)` | overwrite 4 bytes at `off` in little-endian order; traps if out of bounds |
| `push_str("${n}")`, `push_fmt_f(x, digits)` | append an integer's text (an interpolation is written straight into the buffer), or a float with `digits` decimals |
| `buf.size`, `buf[i]`, `buf.get(i)`, `buf[i] = n` | read and overwrite bytes |
| `buf[a..b]`, `buf[a..]`, `buf.slice(...)`, `buf.try_slice(...)` | a new `Buf` holding a copy of those bytes ([Slices](#slices)) |
| `buf.is_empty()` | `buf.size == 0` |
| `contains(p)`, `index_of(p)`, `index_of(p, from)`, `find(p)`, `find(p, from)`, `last_index_of(p)`, `starts_with(p)`, `ends_with(p)`, `count(p)`, `eq_ignore_ascii_case(p)` | as for [`String`](#string-operations), `p` a `String`, `Bytes`, `Buf` or one byte (not for the comparison), read in place |
| `clear` | empty it, keeping the storage |
| `consume(n)` | drop the first `n` bytes in place, shifting any remaining unread bytes to the front (`n <= 0` is a no-op; `n >= buf.size` empties the buffer) |
| `to_s`, `to_bytes` | a `String` or `Bytes` of the contents |

A byte stored by `push_byte`, `buf[i] = n`, `chr` or `repeat_byte` must be in `0..255` (`avant runtime: byte 300 out of range (0..255)`); `n & 255` keeps the low byte on purpose. Many library calls have an `_into(buf)` twin writing into your buffer instead of allocating ([Standard library](#standard-library)).

## Arrays

`Array(T)` is a growable array. A literal's element type is the type of its elements.

```avant
fn main {
  xs = [3, 1, 2]
  xs.push(5)
  puts(xs.size)          // => 4
  puts(xs[0])            // => 3
  xs[0] = 4
  xs.sort()
  puts(xs[0])            // => 1
  puts(xs.sum())           // => 12
  puts(xs.has(5))        // => true

  total = 0
  for x in xs {
    total += x
  }
  puts(total)            // => 12
}
```

### Creating arrays

```avant
class Node {
  id: Int = 0
}

fn main {
  a = [1, 2, 3]                       // Array(Int), from its elements
  b: Array(String) = []               // an empty literal needs a declared type
  c = Array(Float64).new(4)           // four elements, each 0.0
  d = Array(String).new(2, "none")    // two elements, each "none"
  e: Array(Int32) = [1, 2, 3]         // dense: 4 bytes per element
  f = Array(Node).new(2, (i) { Node.new() })                  // two elements, each its own Node
  g = Array(Array(Int)).new(3, (y) { Array(Int).new(4) })   // a grid of 3 rows of 4
  g[0][0] = 7
  puts(g[1][0])                       // => 0
  puts(a.size + b.size + c.size + d.size + e.size + f.size + g.size)   // => 17
}
```

- `Array(T).new(n)` makes `n` elements, each the element type's zero: `0`, `0.0`, `false`, `""`, `nil` for any `T?`, a struct of such fields. It is `n` elements, not room for them, unlike `Buf.new(capacity)` and `Hash(K, V).new(capacity)`, which are empty: for an empty array with room, `xs: Array(T) = []` then `xs.reserve(n)`.
- `Array(T).new(n, value)` makes `n` copies of `value`: a number, a `Bool`, a `String`, `Bytes`, a struct of those, or `nil` for any `T?`. A `T` that is or holds a mutable object (a class, an `Array`, a `Hash`, a `Buf`, a struct or optional holding one) is a compile error, since every element would be that one object.
- `Array(T).new(n, (i) { ... })` runs the block once per index, `0` to `n - 1` in order, its value the element: the form for a `T` with no zero (`Array(Node).new(n)` alone is a compile error naming the ways out), for a grid's separate rows, and for one shared object on purpose (`Array(Node).new(n, (i) { shared })`). `return` in the block returns from the enclosing function, as in `each`; `break` and `continue` are compile errors.
- A negative `n` traps (`avant runtime: Array size -5 is negative`).

### Indexing and bounds

`xs[i]` traps outside `0 <= i < size` ([Traps](#traps)); `xs.get(i)` returns the element or `nil`. `String`, `Bytes` and `Buf` follow the same rule.

```avant
fn main {
  xs = [10, 20, 30]
  puts(xs.get(1) ?? -1)    // => 20
  puts(xs.get(9) ?? -1)    // => -1
  if last = xs.get(xs.size - 1) {
    puts(last)             // => 30
  }
}
```

There are no negative indexes: `xs[-1]` is an index outside the array and traps; `xs.last()` reads the last element (`T?`).

### Slices

`xs[a..b]` is a copy of the elements `a` up to `b`, excluded; `xs[a..=b]` includes `b`, `xs[a..]` runs to the end and `xs[..b]` starts at `0` (`xs[..]` is a whole copy). The same forms work on `String`, `Bytes`, `Buf` and `Array`, and the slice has the receiver's type: a new `Bytes`, `Buf` or `Array(T)` holding a copy, which a change to either one never shows in the other, or a `String` (immutable, so a long slice shares its string's bytes, [Bytes, not characters](#bytes-not-characters)). `xs.slice(a, b)` and `xs.slice(a)` are the same slices written as calls.

```avant
fn main {
  xs = [5, 3, 8, 1, 9]
  puts(xs[1..3].size)                  // => 2
  puts(xs[3..][0])                     // => 1
  puts(xs[..2][1])                     // => 3
  puts(xs[1..=3].size)                 // => 3
  word = "hello world"
  puts(word[6..])                      // => world
  puts(word.try_slice(4, 99) ?? "none")  // => none
}
```

A slice traps unless `0 <= a <= b <= size` (`avant runtime: slice 2..5 out of range (size 3)`); `try_slice(a, b)` and `try_slice(a)` return `nil` instead, as `get` does for an index.

### Array operations

| Operation | What it does |
| --- | --- |
| `xs.size` | number of elements |
| `xs[i]`, `xs[i] = v`, `xs.get(i)` | read (trapping), write, read (`T?`) |
| `xs.push(v)` | append; the storage grows as needed |
| `xs.insert(i, v)` | put `v` at position `i`, the elements from `i` on moving up one; traps unless `0 <= i <= size` |
| `xs.delete_at(i)`, `xs.try_delete_at(i)` | remove the element at `i` and return it, the rest moving down one; `delete_at` traps as `xs[i]` does, `try_delete_at` returns `nil` |
| `xs.concat(ys)`, `a + b` | append `ys`'s elements in place; a new array of `a`'s elements then `b`'s |
| `xs.shuffle(rng)`, `xs.shuffled(rng)` | a random order, with a [`Random`](#stdrandom) passed in |
| `xs.first()`, `xs.last()` | the first or last element as `T?`: `nil` on an empty array |
| `xs.is_empty()` | `xs.size == 0` |
| `xs[a..b]`, `xs[a..]`, `xs[..b]`, `xs.slice(...)`, `xs.try_slice(...)`, `xs.dup()` | a new array: a [slice](#slices), or the whole array |
| `xs.pop()` | remove and return the last element, as `T?`: `nil` on an empty array (`while v = stack.pop() { ... }`); `xs.pop().expect("why")` where the array cannot be empty. The emptied slot is cleared, so the array keeps nothing alive |
| `xs.clear()` | remove every element |
| `xs.truncate(n)` | shrink length to `n` (no-op if `n >= xs.size`, traps if `n < 0`, zeroes dropped reference slots) |
| `xs.reserve(n)` | make room for `n` elements ahead of time |
| `xs.fill(v)` | set every element to `v`; a `v` that is or holds a mutable object (a class, an `Array`, a `Hash`, a `Buf`) is refused, as for `Array(T).new(n, value)` |
| `xs.each (x) { ... }`, `for x in xs` | walk the elements; over structs, `x` is the element in place ([For](#for)) |
| `xs.sort()`, `xs.sort (a, b) { a < b }` | sort in place: by the element's order, or by a lambda that says whether `a` comes first |
| `xs.sorted()`, `xs.sorted (a, b) { ... }` | the same, as a new array |
| `xs.sort_by (x) { key }` | sort in place by each element's key, computed once per element, stably; the key has an order (a number, a `String`, `Bytes`, a type with `fn compare`); a function by name works too (`words.sort_by(by_length)`) |
| `xs.binary_search(v)` | `Int?`: the position of an element equal to `v` in an array sorted by the element's order (the first such one), or `nil`; `log2(size)` comparisons. On a type with its own order, equal means neither comes first |
| `xs.reverse()`, `xs.reversed()` | reverse in place; the same as a new array |
| `xs.has(v)`, `xs.index_of(v)`, `xs.index_of(v, from)`, `xs.last_index_of(v)`, `xs.unique()` | `Bool`; `Int?`, the first position (from `from` on, which outside `0..size` traps as `xs[from..]` does) or the last; by the elements' `==` ([Equality and order](#equality-and-order)), so a struct compares its fields and an array its elements, and an element type without `==` is refused; `unique` is a new array of each value's first occurrence, in order |
| `xs.find (x) { ... }`, `xs.index_of (x) { ... }` | the first element the lambda says `true` for (`T?`), or its position (`Int?`); the walk stops there |
| `xs.min_by (x) { key }`, `xs.max_by (x) { key }` | the first element of the smallest or largest key (`T?`), the key a number, `String` or `Bytes`, computed once per element |
| `xs.delete_if (x) { ... }` | remove the elements the lambda says `true` for, in place, keeping the others in order |
| `xs.min()`, `xs.max()` | `T?`: `nil` for an empty array |
| `xs.sum()` | the total (numeric arrays); traps on overflow |
| `xs.any (x) { ... }`, `xs.all (x) { ... }` | `Bool`, stopping at the first answer |
| `xs.map (x) { ... }` | a new array of each element transformed by the lambda |
| `xs.select (x) { ... }`, `xs.reject (x) { ... }` | a new array of elements for which the lambda returns `true` (`select`) or `false` (`reject`) |
| `xs.reduce(init, (acc, x) { ... })` | fold all elements into one value starting from `init` |
| `xs.flat_map (x) { ... }` | map each element to an array and concatenate the results into one flat array |
| `xs.parallel (x) { ... }` | a new array, computed [in parallel](#parallel) |

- The element order used by `sort`, `min` and `max` exists for integers, `Float64` (NaN after every number), `String` and `Bytes` (byte order); `sort` also orders `Bool` (`false` first), which has no `<` and so no `min` or `max` (`all` and `any` say it). Any other element type sorts with a comparator block. On floats, `min` is the smallest number (NaN only when every element is NaN) and `max` is NaN when any element is.
- `xs.join(sep)` joins an `Array(String)` ([String operations](#string-operations)).
- `map`, `select`, `reject`, `reduce` and `flat_map` compile as inlined loops (no closure allocation), and also accept a function by name or variable (`xs.map(double)`).
- `sort` and `sorted` are stable: elements neither of which comes before the other keep their order (with a lambda, one that says whether `a` comes strictly first, `a.x < b.x`, never `<=`).
- A sort with a lambda (and `sort_by`) is a merge sort that takes the runs already in order as they are, a strictly descending run reversed: at most about n log2 n comparisons, n - 1 on input already in order or strictly descending, and a scratch of half the array, allocated only when two runs merge. A lambda that is no order (`a <= b`, an answer at random) leaves the elements in some order and never loses one. A comparator that removes elements of the array it sorts in place, through another name (a `pop` or a `clear`), stops the program after that comparison (`avant runtime: an element was removed from an Array while a sort with a comparator of it ran …`): a comparator only compares.
- Those builtins (but `parallel`) take a function too, by its name or as a variable holding one: `xs.each(show)`, `xs.any(is_big)`, `xs.sort(by_age)` run the same loop with one call of it per element; a lambda written there is inlined instead.
- One spelling each: `delete_if` (no `retain`), `unique` (no in-place twin), `delete_at` (no `remove`).
- The lambdas given to `each`, `any`, `all`, `find`, `index_of`, `min_by`, `max_by`, `delete_if`, `sort` and `parallel` are compiled as inlined loops; `return` in one ends that element's turn, and a `for` leaves early ([Lambdas given to builtins](#lambdas-given-to-builtins)).
- The parameters of a comparator (`sort`, `sorted`) and of a `parallel` body are copies of the elements: writing one, or calling a method on it that changes its receiver, is a compile error (a comparator only compares; a `parallel` body returns the new element). A block given to a function of your own is a function value: its parameters are copies, as any function's are.

```avant
fn main {
  words = ["pear", "fig", "banana"]
  by_length = words.sorted (a, b) { a.size < b.size }
  puts(by_length[0])                          // => fig
  puts(words.index_of("fig") ?? -1)           // => 1
  puts(words.any (w) { w.size > 5 })          // => true
  puts(words.max() ?? "")                       // => pear
  nums = [1, 2, 3, 4, 5]
  evens = nums.select (n) { n % 2 == 0 }
  doubled = evens.map (n) { n * 2 }
  puts(doubled.reduce(0, (acc, n) { acc + n }))  // => 12
}
```

### Size limits

A `String`, `Bytes` or `Buf` holds at most 2,147,483,647 bytes, an `Array` 2,147,483,647 elements (32-bit sizes), a `Hash` 1,073,741,824 slots. Growing past a limit traps before anything is written (`avant runtime: Buf would exceed 2147483647 bytes`, `Hash would exceed 1073741824 slots`); `fs.read` of a larger file is an `IoError` (`File too large`). One object's storage is also at most 4 GiB less one byte, and an `Array` of 4- or 8-byte elements meets that limit before its element count: an `Array(Int)` holds at most 536,870,911 elements and an `Array(Int32)` 1,073,741,823, and one grown by `push` reaches that ceiling (its last doubling stops there) and past it traps with `avant runtime: Array would exceed 536870911 elements of 8 bytes (one object's storage is at most 4294967295 bytes)`; a `Hash`'s key and value storage is held to the same limit. `Array(T).new(n)` with `n` under 2,147,483,647 but past the storage, and any other object past it, traps when it is allocated: `avant runtime: an object of N bytes would exceed one object's storage (at most 4294967295 bytes)`.

## Hashes

`Hash(K, V)` maps keys to values ([Key and value types](#key-and-value-types)). A lookup returns `V?`: a missing key is `nil`, never a default or a crash.

```avant
fn main {
  stock = ["tea": 12, "milk": 3]     // Hash(String, Int)

  if n = stock["tea"] {
    puts(n)                          // => 12
  }
  puts(stock["cake"] ?? 0)           // => 0
  stock.inc("milk")
  stock.inc("milk", 10)
  puts(stock["milk"] ?? 0)           // => 14
  puts(stock.size)                   // => 2
}
```

### Hash operations

| Operation | What it does |
| --- | --- |
| `["tea": 12, "milk": 3]` | a hash of these entries, set in order (a repeated key keeps its last value); its types are the first entry's, or the declared type's |
| `Hash(K, V).new()`, `[:]` | an empty hash; `[:]` takes its type from a declaration or a parameter (`h: Hash(String, Int) = [:]`) |
| `Hash(K, V).new(capacity)` | an empty hash with room for `capacity` entries before it grows, for a hash whose size is known ahead (a negative capacity traps), as `Buf.new(capacity)` is an empty buffer with room; an array's room is `xs.reserve(n)`, since `Array(T).new(n)` makes `n` elements |
| `h[k] = v` | insert or replace |
| `h[k]`, `h.get(k)` | `V?` |
| `h[k] ?? default` | the value, or `default` for a missing key (one lookup) |
| `h.has(k)` | `Bool`: whether `k` is a key |
| `h.delete(k)` | remove the key; returns the value it held, or `nil` |
| `h.inc(k)`, `h.inc(k, by)` | add to a counter, starting from 0, and give its new value (integer values only; `by` has the value's type); traps on overflow |
| `h.size`, `h.clear()` | number of keys; remove all |
| `h.keys()`, `h.values()` | arrays, in the order the keys were inserted |
| `for k, v in h { ... }`, `h.each (k, v) { ... }` | walk every key with its value, in that order |
| `h.delete_if (k, v) { ... }` | remove the entries the lambda says `true` for, in one pass, keeping the others in order |
| `a == b`, `a != b` | the same keys with equal values (`==` on the values), in any order |

```avant
fn main {
  count = Hash(String, Int).new()
  for w in "the cat and the hat and the bat".split(" ") {
    count.inc(w)
  }
  puts(count["the"] ?? 0)                 // => 3
  if old = count.delete("cat") {
    puts(old)                             // => 1
  }
  keys = count.keys()
  keys.sort()
  puts(keys[0])                           // => and
}
```

```avant
fn main {
  stock = ["tea": 12, "milk": 0, "cake": 3]
  for name, n in stock {
    if n == 0 {
      stock.delete(name)                  // the visited key: allowed
    }
  }
  stock.delete_if (name, n) { n > 10 }
  for name, n in stock {
    puts("${name} ${n}")                  // => cake 3
  }
  puts(stock == ["cake": 3])              // => true
}
```

- **Iteration order is the order of insertion**, for every key type: `keys()`, `values()`, `for` and `each` give the keys in the order they were first set; replacing a value keeps its key's place, and a key deleted and set again goes last. The hashing takes a seed drawn once per process, so keys chosen to collide in one run do not in the next, and `String` keys are hashed by a keyed multiply-mix (wyhash's and foldhash's kind) under a 256-bit secret drawn with it, so knowing the function does not show how to make keys collide; it is fast rather than cryptographic (not SipHash), and no output depends on it (`AVANT_HASH_SEED=n` fixes it, for a measurement that must repeat itself exactly).
- **Changing a hash during its walk:** a walk reads the table in place. Assigning an existing key's value and deleting the key being visited are allowed (the walk goes on with the next one: `for k, v in h { if v == 0 { h.delete(k) } }`). Adding a key would be missed by the walk, and deleting another key (or `clear()`) would change what is left to walk, so each, through the walked name or any other, stops the program after that step (`avant runtime: a key was added to a Hash during its walk, …`, `… a key other than the visited one was deleted from a Hash during its walk …`); collect the keys and change the hash after the walk, or use `delete_if`.
- **A key written as a slice is not built.** When the key of a `String`-keyed `Hash` or `Set` is a slice of a `String` (`s[a..b]`, `s[a..]`, `s[..b]`, `s[a..=b]`, `s.slice(a, b)`, `s.slice(a)`) or of a `Buf` (`buf.to_s()`, `buf[a..b].to_s()`, `buf.slice(a).to_s()`), `h[k]`, `h.get(k)`, `h.has(k)`, `h.inc(k)`, a `Set`'s `has` and `add`, and the store `h[k] = v` hash and compare the slice's bytes where they lie: a lookup allocates nothing, and an insert builds the key once, when the key is absent. The slice traps out of range as it always does. The hash is read in place only when it is a local or a field of one (`h`, `self.index`); any other receiver builds the key first. A growing `Buf` looked up at every byte (`cur.push_byte(c)`, then `dict.has(cur.to_s())`) costs no allocation until a miss.
- Without building the key, `h.get_slice(s, start, stop)` (which also trims spaces around the slice) looks up a slice of `s`, and `h.get_concat(a, b)` looks up `a + b`.

### Key and value types

A key is an integer of any width (`Int`, `Int32`, `UInt32`, `UInt64`), a `Bool`, an enum, a `String`, or a struct whose fields are all of those (or such structs); a value any of those, a `Float64`, a class, an `Array`, a `Hash`, `Bytes`, a `Buf`, any struct, or a union of such types (`Hash(String, Int | String)`). Numbers are stored at their own width, unboxed: a `Hash(Int32, Int32)` entry is 8 bytes, a `Hash(Int, Int)` one 16.

```avant
enum Suit { clubs, hearts }

struct Cell {
  x: Int
  y: Int
}

class Room {
  pub name: String

  fn initialize(name: String) {
    self.name = name
  }
}

fn main {
  seen = Hash(Int32, Int32).new()
  for x in [7, -2, 7, 7] {
    seen.inc(x.to_i32())
  }
  puts(seen[7.to_i32()] ?? 0.to_i32())        // => 3
  names = Hash(Int, String).new()
  names[404] = "not found"
  puts(names[500] ?? "unknown")           // => unknown
  score = Hash(Suit, Float64).new()
  score[Suit.hearts] = 2.5
  puts(score[Suit.hearts] ?? 0.0)         // => 2.5
  walls = Hash(Cell, Bool).new()
  walls[Cell { x: 1, y: 2 }] = true
  puts(walls.has(Cell { x: 1, y: 2 })) // => true
  rooms = Hash(String, Room).new()
  rooms["hall"] = Room.new("Hall")
  if r = rooms["hall"] {
    puts(r.name)                          // => Hall
  }
}
```

- A struct key's hash and `==` come from its fields, as the struct's own `==` does when it defines none: each field in turn, a `String` by its bytes.
- A struct that defines its own equality (`fn equals`) defines its own hash too, `fn hash(h: Hasher)`, which adds to the hasher the values that `equals` compares (`h.add(v)` takes an integer, a `Bool`, an enum, a `String`, or a struct, added by its own hash or field by field); the table then hashes and compares the key by those two methods, and its other fields may be anything. A type with `equals` and no `hash`, or `hash` and no `equals`, is refused at its declaration: equal values must hash alike. The runtime gives the hasher, with its per-process seed and its mixing, for the call only: it is never made by the program, stored (in a field, an optional or a collection), returned or captured, and it may be passed to a helper function or named by a local that adds several values to it.
- A `Float64` key, or a struct key that holds one, is a compile error, since IEEE `==` (`NaN` unequal to itself, `-0.0` equal to `0.0`) agrees with no hash: key by an integer.
- A class key is a compile error, since a class compares by identity and the collector moves objects, and a class's own `equals` reads fields that can change while it is in the table: key by a value the object holds (an id or a name), or by its index in an array. Every refused key or value names what to use instead.
- A struct key of integers, `Bool`s and enums whose size is 1, 2, 4 or 8 bytes (two `Int32` fields, say) is kept as one integer, so it costs what a combined integer key costs.
- A class, an `Array` or a `Hash` value is shared with the table, as a variable would share it; a struct value is a copy, as in an `Array`.
- A value may be optional (`Hash(Int, String?)`) or a union that holds `Nil` (`Hash(Int, Nil | Int | String)`): `h[k]` is then `nil` both for a stored `nil` and for a missing key, and `h.has(k)` tells them apart (`h["a"] = nil` makes `h.has("a")` true; `h.delete("a")` makes it false).

```avant
struct Ticket {
  id: Int
  note: String

  fn equals(other: Ticket): Bool {
    id == other.id
  }

  fn hash(h: Hasher) {
    h.add(id)
  }
}

fn main {
  open = Set(Ticket).new()
  open.add(Ticket { id: 7, note: "printer" })
  puts(open.has(Ticket { id: 7, note: "" }))       // => true
  puts(open.add(Ticket { id: 7, note: "again" }))  // => false
}
```

## Sets

`Set(T)` holds distinct values, each at most once. Its elements are what a `Hash` takes as keys ([Key and value types](#key-and-value-types)), by the same rules: a `Float64`, a class or a struct with its own `equals` and no hash is refused with the reason.

```avant
fn main {
  seen = Set(String).new()
  for w in "the cat and the hat".split(" ") {
    if !seen.add(w) {
      puts("again: ${w}")        // => again: the
    }
  }
  puts(seen.size)                // => 4
  puts(seen.has("cat"))          // => true
  puts(seen.delete("cat"))       // => true
  words = seen.values()
  words.sort()
  puts(words[0])                 // => and

  primes: Set(Int) = [2, 3, 5, 7, 5]
  total = 0
  for p in primes {
    total += p
  }
  puts(total)                    // => 17
}
```

| Operation | What it does |
| --- | --- |
| `Set(T).new()`, `[]` | an empty set; `[]` and an array literal make a set where the type says `Set(T)` (`s: Set(Int) = [1, 2, 3]`, a `Set` parameter, a result) |
| `s.add(v)` | put `v` in; `true` when it was not there |
| `s.has(v)` | `Bool`: whether `v` is in the set |
| `s.delete(v)` | take `v` out; `true` when it was there |
| `s.size`, `s.clear()` | number of elements; remove all |
| `s.values()` | the elements as an array, in the order they were added |
| `for v in s`, `s.each (v) { ... }` | walk every element in that order, in place; during the walk, deleting the visited element is allowed, and adding an element or deleting another stops the program after that step, as in a hash's walk |
| `s.delete_if (v) { ... }` | remove the elements the lambda says `true` for, keeping the others in order |
| `a == b`, `a != b` | the same elements, in any order |

- A set is stored as a `Hash` whose values are one byte nobody reads, and costs what that hash costs; a set is shared as a hash is.
- **Iteration order is the order of insertion**, as a hash's.
- An array literal passed to a `Set` parameter is that set (`count([1, 2, 2])` with `fn count(s: Set(Int))`); where an overload takes an `Array` in that place, the literal is the array.
- Not built yet: union, intersection and difference (a loop over `for` does them).

## Tuples

Lightweight structural value tuples `(A, B)` through arity 8 pack multiple values without declaring a named `struct`:

```avant
fn divmod(a: Int, b: Int): (Int, Int) {
  (a / b, a % b)
}

fn main {
  q, r = divmod(17, 5)
  puts("${q} ${r}")
  pair = ("age", 42)
  puts("${pair.0}=${pair.1}")
  for (k, v) in [("x", 1), ("y", 2)] {
    puts("${k}:${v}")
  }
}
```

<!-- check: output -->
```text
3 2
age=42
x:1
y:2
```

- Tuples are value types (copied on assignment, structural `==`/`!=`, usable as `Hash` keys, `const`, and across `Channel` / `spawn` when their elements are shareable).
- Index elements with `.0`, `.1`, … (and nested `.0.1`), optional-chain with `opt?.0`, or destructure with `a, b = expr`, `(a, b) = expr`, `_, b = expr`, and `for (a, b) in pairs`.

## Structs and classes

A `struct` is a value, copied when assigned or passed; a `class` is a reference to one shared object.

```avant
struct Point {
  x: Int
  y: Int

  fn sum: Int {
    x + y
  }
}

class Counter {
  value: Int = 0

  fn inc: Int {
    self.value += 1
    value
  }
}

fn main {
  p = Point { x: 1, y: 2 }
  q = p                  // a copy
  q.x = 50
  puts(p.x)              // => 1
  puts(q.sum())            // => 52

  c = Counter.new()
  d = c                  // the same object
  c.inc()
  puts(d.value)          // => 1
}
```

### Struct or class

| | `struct` | `class` |
| --- | --- | --- |
| What it is | a value | a reference to an object on the heap |
| Built with | a literal, `Point { x: 1, y: 2 }` | `Counter.new(...)`, which runs `initialize` |
| Assigning or passing it | copies the fields | shares the object |
| Lives | inline in its holder: a local, a field, an array element | in its own allocation, managed by the collector |
| May contain itself | no (it would never end) | yes: `next: Node?` |
| Reach for it when | the thing *is* its data: a point, a pair, a token, a parsed row | the thing has identity or shared, changing state: a connection, a tree node, a cache |

When in doubt, use a struct: it allocates nothing, and no other holder can change it.

### Structs

A struct literal names every field without a default, in any order; a copy is independent of the original. When a local variable or parameter has the same name as a field, you can omit `: value` (**field punning**): `Point { x, y }` is `Point { x: x, y: y }`, and mixes freely with explicit fields (`Point { x, y: 10 }`).

A method's change to its struct receiver is the caller's (no `mutating` mark); a struct argument is a copy, so a change through a parameter stays in the callee. A struct reached through an index or a field is changed where it is stored: `xs[i].x = v`, `xs[i].scale(4)`, `xs[i].pos.x = v`, `obj.pos.x = v` and `obj.pos.scale(4)` change the element or the field, and so does the variable of `for p in xs` and the parameter of `xs.each (p) { ... }` ([For](#for)); `q = xs[i]` copies it. While a method that changes its receiver runs on an array's element, and the call may reach that array (an argument, a lambda or the receiver's own fields may lead to it), the array is frozen: a change of its size or order through any path (`push`, even with room, `pop`, `clear`, `reserve`, `sort`, `reverse`, `delete_if`, `insert`, `delete_at`, `concat`, `shuffle`) stops the program, naming the method call (`avant runtime: push on an array while Pos.grow, called on one of its elements, runs: …`), since the method's receiver is the element's place in the buffer. Element stores and reads through other paths, and reassigning the field or the variable that holds the array, stay allowed (the old array keeps the write). To change the array inside such a method, copy the element, call the method on the copy and store it back (`p = b.ps[i]; p.grow(b); b.ps[i] = p`). If the method starts a task that reads the array (`spawn { xs.size }`), a store to its receiver while that task runs stops the program (`avant runtime: a store to the receiver of Pos.tally, an element of an array a running task reads: …`, at the store), since it would change an element the task reads; before the task starts and after its join the stores pass. Cost: none for a call that cannot reach the array; otherwise two atomic operations a call, and in a program that spawns and has such a call, one runtime call per store through a struct method's receiver. A Hash gives its value as an optional copy (`h[k]` is `nil` when the key is absent), so `h[k].x = v` is a compile error: open it, change it and store it back (`if v = h[k] { v.x = 1; h[k] = v }`); the parameters of `h.each (k, v) { ... }` are copies too, and writing one is a compile error.

```avant
struct Vec {
  x: Int
  y: Int

  fn scale(k: Int) {
    self.x = x * k
    self.y = y * k
  }
}

fn scaled_sum(v: Vec): Int {
  v.scale(100)             // changes this function's copy
  v.x + v.y
}

fn main {
  a = Vec { x: 1, y: 2 }
  a.scale(4)               // changes a
  puts(a.x)                // => 4
  puts(scaled_sum(a))      // => 1200
  puts(a.x)                // => 4
}
```

A field default is any expression that uses neither `self` nor another field, evaluated at each literal that leaves the field out, after the fields it names. A struct with a default has no zero value: a class field of its type needs a default or `initialize`, and `Array(T).new(n)` needs a value.

```avant
struct Opts {
  port: Int
  loops: Int = 4
  name: String = "srv"
}

fn main {
  a = Opts { port: 80 }
  b = Opts { port: 81, name: "api" }
  puts("${a.port} ${a.loops} ${a.name}")   // => 80 4 srv
  puts("${b.port} ${b.loops} ${b.name}")   // => 81 4 api
}
```

### Classes

`Type.new(...)` allocates the object and calls `initialize` with the arguments; a class whose fields all have a starting value needs no `initialize`.

```avant
class Account {
  owner: String
  balance: Int = 0
  history: Array(Int) = []

  fn initialize(owner: String) {
    self.owner = owner
  }

  fn deposit(amount: Int) {
    self.balance += amount
    history.push(amount)
  }
}

fn main {
  a = Account.new("ada")
  a.deposit(40)
  a.deposit(2)
  puts("${a.owner}: ${a.balance} in ${a.history.size} deposits")   // => ada: 42 in 2 deposits
}
```

A parameter of a class's `initialize` written `self.name` is a **field parameter**: it has the field's type and is assigned to it before the body, in parameter order (`fn initialize(self.owner) { }` is `fn initialize(owner: String) { self.owner = owner }`); it may have a default (`self.limit = 10`).

```avant
class Span {
  start: Int
  stop: Int
  label: String = ""

  fn initialize(self.start, self.stop, self.label = "span") {
  }

  fn size: Int {
    stop - start
  }
}

fn main {
  s = Span.new(2, 9)
  t = Span.new(0, 1, label: "t")
  puts("${s.label} ${s.size()} ${t.label}")   // => span 7 t
}
```

`Type { fields }` builds a struct only; a class is always built with `.new()`.

#### Immutable classes (`const class`)

A `const class` is a class whose fields can only be set in `initialize` and must hold immutable or shareable values (numbers, `Bool`, `String`, `Bytes`, other `const class`es, structs of those, or `Channel`/`Mutex`). Because its state never mutates after construction, it can be freely shared across `spawn`, `.parallel`, channels, and HTTP handlers with no copy and no lock.

```avant
const class Config {
  pub host: String
  pub port: Int

  fn initialize(self.host, self.port) {
  }
}

fn main {
  cfg = Config.new("127.0.0.1", 8080)
  h = spawn { "${cfg.host}:${cfg.port}" }
  puts(h.join() ?? "")    // => 127.0.0.1:8080
}
```

#### Inline fixed-size array fields

A `struct` or `class` field may be a fixed-size inline array `T[N]` for any zero-initializable element type `T` (integers, floats, `Bool`, `Ptr`, and nilable references `X?`), embedded directly inside the object's payload with no secondary heap allocation. Inline array fields are zero-initialized automatically, expose compile-time `.size`, support bounds-checked indexing (`a[i]`, `a[i] = v`), and participate in exact GC pointer-map tracing and write barriers when `T` is a nilable reference.

### Clone

`x.clone()` is a deep copy: a new object whose fields are copies, so a change to one side is never seen on the other.

```avant
class Cart {
  owner: String
  items: Array(String) = []
  counts: Hash(String, Int) = Hash(String, Int).new()

  fn initialize(self.owner) {
  }
}

fn main {
  a = Cart.new("ada")
  a.items.push("tea")
  b = a.clone()
  b.items.push("milk")
  b.counts["tea"] = 2
  puts("${a.items.size} ${b.items.size} ${a.counts.size}")   // => 1 2 0
}
```

- Every class and struct has it, derived from its fields: a class field is cloned in turn, an `Array`, `Hash` or `Set` is copied at every level (its class elements cloned), a struct is copied with its class fields cloned, an optional is cloned by its value, a union of several types by its member's own clone (`Int | Box` copies the `Box`; a [recursive alias](#a-recursive-alias) is copied at every level, as its arrays and hashes are). `initialize` does not run: the copy's fields are the original's, copied.
- What cannot change is shared, since a copy would read the same: numbers, `Bool`, enums, `String`, `Bytes`. A `Channel` or a `Mutex` field is shared too, as a task shares one: the copy talks to the same channel and locks the same value.
- `clone` exists on arrays, hashes, sets, optionals and unions too (`grid.clone()`), and on every other value, where it is the value itself.
- Refused at compile time, naming the field: a `fn` field (a function may capture mutable state the copy would share), a `Ptr` (C memory), a `JoinHandle` and a `Buf`, also as a union's member.
- A type cannot define its own `clone`: a clone is always this deep copy.
- The copy follows the type, recursively, as a recursive function would: an object reached twice is copied twice, a chain is copied one call deeper per link (a linked list of 100,000 nodes runs out of stack in a `--debug` build, as any recursion that deep does), and a cycle never ends. Copy such structures with a loop of your own.

### Field initialization

No class field is ever read unset (a struct has no `initialize`: [Structs](#structs)). Each field gets, in order:

1. **A default**: any expression that uses neither `self` nor another field (`xs: Array(Int) = []`, `seen: Hash(String, Int) = Hash(String, Int).new()`, `at: Span = regex.Span.new(0, 0)`), evaluated at each construction, in declaration order, before `initialize` (compute a value from other fields in `initialize`).
2. **The type's zero**, if it has one and there is no default: `0`, `0.0`, `false`, `""`, `nil` for any `T?`, a null `Ptr`, a struct of such fields.
3. **`initialize`**, for every other field (a class, `Array`, `Hash`, `Buf`, `Bytes`, a `fn`, a union without `nil`, a struct holding one): it must set the field on every path, before reading it and before `self` is used as a value or a method of `self` is called.

Breaking rule 3 is an error naming the field and the ways out: set it, give it a default, or make it optional (`left: Node?`, one pointer; a function as `cb: (fn(Int): Int)?`).

### Methods and self

A method is a `fn` in the type's body; `self` is its receiver.

- A field is **read** bare (`x`) or as `self.x`, and **written** only as `self.x = ...`: a bare `x = ...` on a field is an error naming both ways out (`self.x =`, or another name for the local).
- A method of the same type is called bare (`sum()`) or as `self.sum()`.
- A bare name is, in order: a local or parameter, a field, a method of the receiver, then a function. When two fit, it is an error:
  - a bare call fitting both a method and a function asks for `self.name(...)` or the function's qualified name;
  - a module qualifier (`util.twice(3)`) that is also a method of the receiver asks for `self.util` or another name for the method.
- Every method call takes parentheses: `q.sum()`, not `q.sum` ([Functions](#functions)).
- Methods are not values. `box.f(x)` calls the method `f`, or the function in the field `f` (as `(box.f)(x)` does); a field and a method of one name are an error at the declaration (`Box.f is both a field and a method`).

### External methods

A method may be declared outside the type, as a function with a receiver parameter, under the body's rules with the receiver's name for `self` (`p.x = ...`; an ambiguous bare call asks for `p.name(...)`). A lambda in it cannot capture the receiver (copy it into a local). A builtin type's receiver (`String`, `Bytes`, `Buf`, an integer type, `Float64`, `Bool`, an `Array`, a `Hash`, a `Set`) is always named.

<!-- check: run pre=point_decl -->
```avant
fn (p: Point) scaled(s: Int): Point {
  Point { x: x * s, y: y * s }
}

fn main {
  p = Point { x: 3, y: 4 }
  puts(p.scaled(2).x)   // => 6
}
```

<!-- check: hidden id=point_decl
struct Point {
  x: Int
  y: Int
}
-->

So a module adds methods to a type it does not own: an enum, and the builtin `String`, `Bytes`, `Buf`, `Int`, `Int32`, `UInt32`, `UInt64`, `Float64` and `Bool` (the standard library's `bytes.compress` is one; `fn (n: Int) clamp(lo: Int, hi: Int): Int` is called `n.clamp(0, 10)`), and `Array`, `Hash` and `Set`, on one element type or on all of them:

```avant
fn (xs: Array(T)) second: T? {
  xs.get(1)
}

fn (xs: Array(Int)) total: Int {
  t = 0
  for x in xs {
    t += x
  }
  t
}

fn (h: Hash(String, V)) has_all(ks: Array(String)): Bool {
  for k in ks {
    if !h.has(k) {
      return false
    }
  }
  true
}

fn main {
  puts([7, 8].second() ?? 0)                   // => 8
  puts([1, 2, 3].total())                      // => 6
  puts(["a": 1, "b": 2].has_all(["a", "b"]))   // => true
}
```

- A container's method is declared on its receiver's type: `Array(Int)` is one element type (another method of the same name may serve `Array(String)`), `Array(T)` every one, the type parameters taken from the receiver at each call. A call on a receiver no declaration fits names the types the method is declared on; a generic and a specific declaration of one name are refused as declared twice.

- A builtin type keeps its own methods and fields: `fn (s: String) to_s`, `fn (b: Bytes) size` or `fn (n: Int) abs` is refused where declared.
- An external method of a builtin type is seen like a function (in its module, and in importers when `pub`); a `pub` one of a program's type is seen wherever the type is.
- Two modules may each add a same-named method to a builtin type; a call that sees both (two imports, or an import and its own) is an error naming the two modules: call from a module that sees one. On a program's type, a second method of one name and parameter types is refused where declared, naming the first's module, unless both are private.

### Type-level functions

`fn self.name(...)` in a type's body declares a function called on the type itself, the usual home of named constructors (the library's `json.Json.parse`, `regex.Regex.compile`). It may share a method's name when their parameters differ, as two methods may ([Overloads and defaults](#overloads-and-defaults)): `Box.make()` calls the type-level function and `b.make(2)` the method; with the same parameters the second is refused (`method Box.make is already defined`).

```avant
struct Money {
  cents: Int

  fn self.zero: Money {
    Money { cents: 0 }
  }

  fn self.of(units: Int): Money {
    Money { cents: units * 100 }
  }
}

fn main {
  puts(Money.zero().cents)     // => 0
  puts(Money.of(3).cents)    // => 300
}
```

### Overloads and defaults

Functions or methods may share a name when their arity or argument types differ (the result type alone does not overload); so may a type's [type-level function](#type-level-functions) and its method. Defaults are trailing, filled in at the call site.

```avant
fn show(n: Int): String {
  "int ${n}"
}

fn show(s: String): String {
  "string ${s}"
}

fn pad(s: String, width: Int = 8, fill: String = "."): String {
  out = s
  while out.size < width {
    out = out + fill
  }
  out
}

fn main {
  puts(show(7))            // => int 7
  puts(show("x"))          // => string x
  puts(pad("ab"))          // => ab......
  puts(pad("ab", 4))       // => ab..
  puts(pad("ab", 4, "*"))  // => ab**
  puts(pad("ab", fill: "-"))            // => ab------
  puts(pad("ab", fill: "+", width: 3))  // => ab+
}
```

- **Named arguments:** a defaulted parameter no positional argument reaches may be named once, after the positional arguments, in any order (`pad("ab", fill: "-")`; `pad(s: "ab")` is refused). The positional arguments choose the overload. Arguments are evaluated left to right as written, then the omitted defaults. A defaulted parameter's name is part of the function's public surface; builtins and function values take arguments by position.
- A default is evaluated at each call that omits it, in the function's module: it may call that module's private functions, and its names never mean the caller's.
- A default may name an earlier parameter (`fn span(a: Int, b: Int = a + 1)`), with its declared type; the argument is evaluated once (`span(next())` calls `next` once).
- A method whose parameters all have defaults is called `conn.recv()`.

### Operator methods

An operator is a method named by it: `+`, `-`, `*`, `/`, `%`, `&+`, `&-`, `&*`, `&`, `|`, `^`, `<<`, `>>` (one parameter, the right operand); `fn -` with no parameter (`-x`); `fn []`, taking the index or several (`g[x, y]`), reads `c[i]`, and `fn []=`, taking the index, then the value, writes `c[i] = v`. `!`, `&&`, `||` and `~` cannot be defined; equality and order are the named methods `fn equals(other: T): Bool` and `fn compare(other: T): Int`, which `==`, `!=` (always `!(a == b)`), `<`, `<=`, `>` and `>=` call ([Equality and order](#equality-and-order)); a struct without `fn equals` compares its fields. A method declared `fn ==` or `fn <` is refused with the one to write.

`at += delta` is `at = at + delta`, and `g[i] += 1` reads with `[]` and writes with `[]=`; the place is read twice, so it must be a name, a field, or an element at a name or a literal (`xs[i] += d`, not `xs[next()] += d`).

```avant
struct Vec2 {
  x: Int
  y: Int

  fn +(other: Vec2): Vec2 {
    Vec2 { x: x + other.x, y: y + other.y }
  }

  fn equals(other: Vec2): Bool {
    x == other.x && y == other.y
  }

  fn hash(h: Hasher) {
    h.add(x)
    h.add(y)
  }
}

fn main {
  v = Vec2 { x: 1, y: 2 } + Vec2 { x: 10, y: 20 }
  puts(v.x)                           // => 11
  puts(v == Vec2 { x: 11, y: 22 })    // => true
  v += Vec2 { x: 1, y: 1 }
  puts(v.y)                           // => 23
}
```

```avant
class Grid {
  cells: Array(Int)
  width: Int

  fn initialize(width: Int, height: Int) {
    self.width = width
    self.cells = Array(Int).new(width * height)
  }

  fn [](x: Int, y: Int): Int {
    cells[y * width + x]
  }

  fn []=(x: Int, y: Int, v: Int) {
    self.cells[y * width + x] = v
  }
}

fn main {
  g = Grid.new(3, 2)
  g[2, 1] = 7
  puts(g[2, 1])     // => 7
}
```

### No inheritance

No `class B < A`, abstract methods or dynamic dispatch, so every call is direct and every layout known. Behaviour is shared by:

- **Composition**: a field of another type, forwarding what it needs.
- **[Interfaces](#interfaces) as bounds**: a generic function takes any type that opted in, compiled once per type, with no vtable.
- **Unions** for "one of several types", taken apart with `switch` ([Unions](#unions)).

## Errors

A function that can fail returns a union of its result and its failures (types marked `Error`, or `nil`); nothing is thrown or unwinds.

<!-- check: run id=errors_intro -->
```avant
class ParseError: Error {
  message: String

  fn initialize(message: String) {
    self.message = message
  }
}

fn parse_age(s: String): Int | ParseError {
  n = s.to_i() ?? return ParseError.new("not a number: ${s}")
  if n < 0 || n > 150 {
    return ParseError.new("out of range: ${n}")
  }
  n
}

fn age_gap(a: String, b: String): Int | ParseError {
  x = parse_age(a)?            // a failure here returns from age_gap
  y = parse_age(b)?
  (x - y).abs()
}

fn main {
  puts(age_gap("40", "31") ?? -1)       // => 9
  if gap = age_gap("40", "old") {
    puts(gap)
  } else {
    puts("could not compare")           // => could not compare
  }
}
```

**In any union, the failures are `Nil` and every member marked `Error`; the rest is the success value.** A plain `else` does not see the error; `else e` does ([Reading the error itself](#reading-the-error-itself)).

### Propagate, replace, branch

| Form | On success | On failure | Use it when |
| --- | --- | --- | --- |
| `x?` | gives the value | returns the failure from the current function | the caller should decide |
| `x ?? fallback` | gives the value | gives `fallback`, evaluated only then | a default makes sense |
| `x ?? return v` (also `?? return`, `?? break`, `?? continue`) | gives the value | leaves | the failure ends this function or iteration |
| `x ?? panic("why")` | gives the value | [traps](#traps) with the message | the failure is a bug |
| `v = x else e { ...; continue }` | gives the value (or `T?` for `T? \| E`) | runs the block with `e` (the `Error` member(s)), which leaves or yields a fallback value of `v`'s type; also works on `return x else e { ... }` | the failure is handled inline, then either leaves or substitutes a fallback |
| `if v = x { ... } else { ... }` | runs the block with `v` | runs the `else` (`else e` names the failure) | each outcome needs code |

These are the forms of [Opening an optional](#opening-an-optional): `T?` is the union whose only failure is `nil`.

- `x?` needs the function's result to hold every failure of the value (`nil` included); otherwise:

<!-- check: error pre=parse_error_decl -->
```avant
fn double(s: String): Int {
  parse_age(s)? * 2
}

fn main {
  puts(double("21"))
}
```

<!-- check: stderr -->
```text
error[E4000]: postfix ? on Int | ParseError would return ParseError, but the function returns Int; give it a result that includes ParseError, or handle the failure with if-assign or ??
```

- `?` returns from a lambda whose result type holds the failure (`(): Int | ParseError { ... }`); it is refused in a `spawn` block and in a lambda given to a builtin (`each`, `parallel`, `sync.Mutex.with`, ...), where it has nowhere to return the failure: a `for` loop's `?` returns from the function. When the operand holds both `Nil` and one or more `Error` types (such as `AnyData | CodecError` or `String? | CodecError`) and the enclosing result type accepts the `Error` members without `Nil`, `?` propagates only the `Error` members and keeps `Nil` in the success value.
- These forms are compile errors on a union with no failure (`Int | String`) or only failures (`IoError | ParseError`).
- An optional error (`ParseError?`) is a `T?`: if-assign and `??` give the error when not `nil`; `?` is refused.

<!-- check: hidden id=parse_error_decl
class ParseError: Error {
  message: String

  fn initialize(message: String) {
    self.message = message
  }
}

fn parse_age(s: String): Int | ParseError {
  n = s.to_i() ?? return ParseError.new("not a number: ${s}")
  if n < 0 || n > 150 {
    return ParseError.new("out of range: ${n}")
  }
  n
}
-->

### Nothing or a failure

A function or lambda with no success value returns `Void | E`: the end of its body or a bare `return` succeeds, `return e` or a tail expression of type `E` (or `Void | E`) returns it directly; `?` passes the failure up and `f() else e { ... }` reads it (a guard without an assignment). Generic parameters bounded by `E: Error` also work in `Void | E`.

<!-- check: run id=void_result -->
```avant
class SaveError: Error {
  message: String

  fn initialize(message: String) {
    self.message = message
  }
}

fn check_name(name: String): Void | SaveError {
  if name.size == 0 {
    return SaveError.new("an empty name")
  }
}

fn save(name: String, body: String): Void | SaveError {
  check_name(name)?            // a failure here returns from save
  if body.size > 10 {
    return SaveError.new("too long: ${body.size} bytes")
  }
  puts("saved ${name}")
}

fn main {
  save("notes", "hello") else e {
    puts(e.message)
    return
  }                              // => saved notes
  save("", "hi") else e {
    puts(e.message)              // => an empty name
    return
  }
}
```

- `save("a", "b")` alone is a compile error ([Errors cannot be dropped](#errors-cannot-be-dropped)): write `?`, `else e { ... }`, `?? return`, or `_ =`.
- `if v = save(...)` and `v = save(...) else e` are refused (no value to bind); a `switch` reads the failure (`case e: SaveError { ... } else { ... }`).
- `Void` stands only beside failures marked `Error` (`Void | IoError`, `Void | A | B`; `Void | Int` and `Void | E?` are refused). `Void | E` with a class `E` is one pointer, `Void` its null.
- `fs.make_dir` and `fs.delete` return `Void | IoError`, and so does a [`sync.Mutex.try_with`](#channel-and-mutex) whose block ends without a value.

### Declaring an error

An error type is a class or struct marked `: Error` with a `String` field `message` or a method `fn message: String` (an enum, [below](#an-enum-as-an-error)); `e.message` reads it either way (a method's parentheses may be left off, on every type marked `Error`), and interpolation prints it.

```avant
struct TooLong: Error {
  limit: Int

  fn message: String {
    "longer than ${limit} bytes"
  }
}

fn check(s: String): String | TooLong {
  if s.size > 5 {
    return TooLong { limit: 5 }
  }
  s
}

fn main {
  puts(check("short") ?? "rejected")       // => short
  puts(check("too long") ?? "rejected")    // => rejected
  e = TooLong { limit: 5 }
  puts("failed: ${e}")                     // => failed: longer than 5 bytes
}
```

`Error` is a marker on the declaration and a [bound](#bounds), not a type to store; no type may be named `Error`. The standard library's error types are marked — such as `IoError`, `ProcessError`, `JsonError`, `RegexError`, `HttpError`, `SqliteError`, `TlsError`, `HexError`, `TaskError`, and the error enums `ZlibError`, `Base64Error`, `MutexError` and `WsSendError` ([An enum as an error](#an-enum-as-an-error)).

### Causes

A field `cause` holds the error that caused this one: an `Error` type, a union of them, or an optional one. Interpolation prints it after the message, outermost first; a `switch` tells a union's members apart.

```avant
import std.json
import std.fs

class ConfigError: Error {
  message: String
  cause: IoError | json.JsonError

  fn initialize(message: String, cause: IoError | json.JsonError) {
    self.message = message
    self.cause = cause
  }
}

fn load(path: String): json.Json | ConfigError {
  text = fs.read(path) else e {
    return ConfigError.new("cannot load ${path}", e)
  }
  json = json.Json.parse(text) else e {
    return ConfigError.new("bad config in ${path}", e)
  }
  json
}

fn main {
  _ = fs.write("app.json", "{\"port\": ")
  _ = load("app.json") else e {
    puts("${e}")       // => bad config in app.json: invalid JSON at byte 9: unexpected end of data
    switch e.cause {
      case IoError { puts("could not read it") }
      case j: json.JsonError { puts("at offset ${j.offset ?? -1}") }   // => at offset 9
    }
    return
  }
}
```

- An optional cause (`cause: JsonError?`, `cause: IoError | JsonError | Nil`) prints nothing when it is `nil`; if-assign opens it (`if c = e.cause`), giving the error or the union of errors.
- Any other type is refused: `ConfigError is marked Error, so its field cause must be an Error type, a union of them (cause: IoError | JsonError) or an optional one (cause: E?), got String`.

### An enum as an error

An enum marked `: Error` has its members as failures, each one's message its name unless the enum defines `fn message: String`.

```avant
enum ParseError: Error { empty, not_a_number }

fn parse_digit(s: String): Int | ParseError {
  if s.size == 0 { return ParseError.empty }
  c = s[0]
  if c < 48 || c > 57 { return ParseError.not_a_number }
  c - 48
}

fn main {
  puts(parse_digit("7") ?? -1)            // => 7
  puts(parse_digit("x") ?? -1)            // => -1
  switch parse_digit("") {
    case d: Int { puts(d) }
    case e: ParseError {
      puts("failed: ${e}")                // => failed: empty
      switch e {
        case empty { puts("nothing to read") }        // => nothing to read
        case not_a_number { puts("not a digit") }
      }
    }
  }
}
```

It is read, refused as dropped and discarded like any error; a `switch` over the result names it as a member. `e.message` reads the message, as on every error.

The library's errors that are a kind and nothing else are enums (for example `ZlibError`, `Base64Error`, `MutexError`, and `std.http`'s `WsSendError`). The errors that carry data stay classes (such as `IoError`, `JsonError`, `RegexError`, `ProcessError`, `HttpError`, `SqliteError`, `TlsError`, `HexError`, and `TaskError`).

### Errors cannot be dropped

A statement whose value can be an error is a compile error:

<!-- check: error pre=parse_error_decl -->
```avant
fn main {
  parse_age("12")
}
```

<!-- check: stderr -->
```text
error[E4000]: this statement drops a value that can be an error (Int | ParseError); handle it (if-assign or ??), pass it up with ?, or discard it on purpose with _ = ...
```

<!-- check: run body pre=parse_error_decl -->
```avant
_ = parse_age("12")     // computed, then dropped: visibly
```

### Reading the error itself

`else e` names the failure. After an assignment or `return` it is a guard: the block runs on an `Error` failure and either leaves (`return`, `break`, `continue` or [`exit`](#output)) or yields a fallback value of the success type (for `T? | E`, `e` has type `E` and the guard evaluates to `T?`). After an if-assign, `else e` names the failure for an `else` block that need not leave.

<!-- check: run pre=parse_error_decl -->
```avant
fn total_age(xs: Array(String)): Int {
  total = 0
  for s in xs {
    age = parse_age(s) else e {
      puts("skipped: ${e.message}")   // => skipped: not a number: old
      continue
    }
    total += age
  }
  total
}

fn main {
  puts(total_age(["40", "old", "31"]))  // => 71
  if age = parse_age("200") {
    puts("age ${age}")
  } else e {
    puts("giving up: ${e}")             // => giving up: out of range: 200
  }
}
```

- `e` is the one failure member, or the union of several (`Int | IoError | ParseError` gives `IoError | ParseError`), told apart with a `switch`.
- Where the only failure is `nil` (`Int?`), a guard, named or not, is refused: use `?? return`, `?? break` or `?? continue`.
- `else e` follows a plain assignment (`v = f()`, `self.n = f()`, or `_ = f()` to read only the failure) or a `return` (`return f() else e { ... }`), not `+=`; after an if-assign it needs the condition's one binding, not a list.
- A `switch` over the result handles each outcome, the failure a member like the others.

<!-- check: run pre=parse_error_decl -->
```avant
fn main {
  switch parse_age("old") {
    case age: Int { puts("age ${age}") }
    case e: ParseError {
      puts(e.message)             // => not a number: old
    }
  }
}
```

### Traps

A *bug* (an index out of range, an overflow, a misused API) is a trap: the program prints one line and exits with status 1; it cannot be caught. `panic(message)` is the trap a program raises itself, when a value it cannot go on without is missing or wrong ([below](#raising-a-trap-panic)).

<!-- check: trap -->
```avant
fn main {
  xs = [1, 2, 3]
  puts("before")
  i = 5
  puts(xs[i])
}
```

<!-- check: stderr -->
```text
avant runtime: index 5 out of bounds (size 3) in main (main.av:5:10)
```

The line, written after stdout is flushed, is `avant runtime: WHAT` and where:

| Where the trap is | The line names | Example |
| --- | --- | --- |
| at one operation: `panic`, `expect` on `nil`, the number conversions, shifts, `buf[i] = n`, `buf.push_byte(n)`, `Array(T).new` with a negative size, `main`'s exit status, a C string result that is NULL | that operation's position | `avant runtime: xs has an element at main.av:7:15` |
| an integer overflow, a division by zero | the function and the operation's line, with its column when the line has one such operation | `avant runtime: integer overflow in twice (main.av:10:5)` |
| an index out of bounds | the function, and where it starts | `avant runtime: index 5 out of bounds (size 3) in main (main.av:1:1)` |
| inside a runtime function: a slice's bounds, `chr`, `repeat_byte`, `sum`, a `Hash` counter, `fmt_float`'s precision, a parse base, `split` with an empty separator, `chars` on invalid UTF-8 | the operation and its values; no position yet | `avant runtime: slice 4..2 out of range (size 5)` |

The second and third rows share one exit a line, or a function, so that hot loops stay fast: the checks of one line (or one function's indexing) still fold into one branch.

**A broken precondition of a library function names the program's call**, not the line inside the library that checks it: `n.to_s(base)` with a base outside 2..36, `clamp` with `lo > hi`, `process.env_set` with a name holding `=`, `time.sleep_ms` with a negative time, `random.Random.int` with an empty range, `random.bytes` with a size out of range.

<!-- check: trap -->
```avant
fn main {
  puts(10.to_s(37))
}
```

<!-- check: stderr -->
```text
avant runtime: to_s(base) needs base in 2..36, got 37 at main.av:2:10
```

- A function of the standard library or the prelude that raises `panic` or `expect` takes its caller's site as a hidden argument, and passes it on when it calls another such function, so the line named is the program's own (Rust's `#[track_caller]`, decided at compile time: no unwinding). Every precondition the library checks (a negative sleep, a closed `Regex`, a route registered while serving, a header value with CR or LF, a limit out of range) is raised this way, with `panic`, so its trap names the program's call (`avant runtime: regex.Regex used after close at main.av:12:9`). A trap inside a library function that is not a precondition (an index out of range, an overflow) names the library's own line.
- The cost is that argument at the calls of those few functions (a constant, folded away where the call is inlined); a program that calls none of them compiles to the same code as without it.
- Called through a function value, such a function names its own line in the library.

| What traps | The form that does not |
| --- | --- |
| `xs[i]`, `s[i]`, `buf[i]` outside the bounds | `.get(i)`, which returns `T?` |
| `x.expect("why")` on `nil` | `if v = x`, `x ?? fallback`, `x?` |
| `+`, `-`, `*`, `abs`, `sum`, `inc` overflowing | `&+`, `&-`, `&*` to wrap |
| `/`, `%` by zero | test the divisor |
| `to_i`, `to_i32`, `to_u32`, `to_u64` out of range | `wrap_i`, `wrap_i32`, `wrap_u32`, `wrap_u64` |
| a shift amount outside the width | `x.try_shl(n)`, `x.try_shr(n)`, which return `T?` |
| a slice with `start > stop` or outside the value | `try_slice`, which returns `T?` |
| a byte outside `0..255` | `n & 255` |
| `chars` on invalid UTF-8 | `String.from_utf8`, which returns `String?` |
| growing past a [size limit](#size-limits) | |

#### Raising a trap: `panic`

`panic(message)` prints `avant runtime: MESSAGE at FILE:LINE:COL` after flushing standard output and exits with status 1, as the traps above do. It never returns, so it stands where `return` may: after `??`, at the end of a block, a guard's `else`, a `switch` arm or an `if` branch used as a value.

<!-- check: trap -->
```avant
fn main {
  port = "80a".to_i() ?? panic("the port is not a number")
  puts(port)
}
```

<!-- check: stderr -->
```text
avant runtime: the port is not a number at main.av:2:26
```

- `panic` takes one `String`; in a spawned task it ends the task as any trap does, and `join` gives a `TaskError` whose `what` is the message ([When a task traps](#when-a-task-traps)).
- `exit(status)` also never returns and stands after `??` too (`?? exit(2)`); it prints nothing.
- `panic`, after Valk's `panic` (valk-lang/valk, MIT).

**A trap ends the whole process**, except in a spawned task ([When a task traps](#when-a-task-traps)) and in an `std.http` handler, where it fails only its request ([HTTP server](#http-server)). The exceptions keep their own limits (a trap inside a C callback, and the runtime's own stops, still end the process), so run servers under a supervisor (systemd's `Restart=`, a container restart policy, or [pre-forked workers](#pre-forked-workers) via `http.serve_workers`).

**A stack overflow stops the program** like a trap: calls nested deeper than their thread's stack holds (a recursion without an end, a derived `clone()` of a very long list) print one line after what the program printed, naming the innermost function of the program and the thread, and exit with status 1:

```text
avant runtime: stack overflow in depth on the main thread: the calls nest too deep for its 8 MiB stack
```

A stack's size is the process's limit (`ulimit -s`, 8 MiB by default on Linux), for the main thread and the runtime's own threads alike. The program's output comes first; when the overflow happened inside the C library itself (which may be in the middle of writing that output), what earlier writes left in the buffer comes first, whole (on glibc). In a task (`... in a task: the calls nest too deep for a pool worker's 8 MiB stack`) and in an HTTP handler it ends the whole program too, not only the task or the request: a stack cannot be given back safely at any instruction. Each thread the runtime knows gets a small signal stack of its own when it starts, so this costs nothing per call; a C thread gets one at its first callback (a thread-local test at every callback). When the program has its private temporary directory (`std.testing`'s `temp_dir`, the compiler's own), the directory is removed, after the child process a `process.run` waits on is stopped.

**A fault in C code is named too**, after what the program printed: a C function (yours, a library's, the C library's) that reads or writes through a null or bad pointer prints one line naming the program's function that called into C and the thread, and the process then dies by the signal as before (status 139 for `SIGSEGV`, 135 for `SIGBUS` in a shell; a core dump where the system keeps one), its private temporary directory removed as above:

```text
avant runtime: segmentation fault in main on the main thread: address 0x0 is not mapped (a null pointer, most likely in C code)
```

A bus error (`SIGBUS`: a mapped file cut short) reads `avant runtime: bus error in ...`. A `SIGSEGV` sent with `kill` has no message, and a C library that installed its own handler first keeps it.

**A failed write to standard output stops the program** like a trap (`avant runtime: cannot write to standard output: No space left on device` on a full disk or `/dev/full`, status 1), checked at every `puts`. A closed pipe (`prog | head`) kills it by `SIGPIPE` (status 141 in a shell), reset to the default before `main` even if the parent ignored or blocked it (a CI runner, a shell's `trap '' PIPE`).

### Nil, error or trap

| The situation | Use | The caller |
| --- | --- | --- |
| Absence is normal: a lookup, a parse, an empty collection | `T?` | must open it before using the value |
| The operation can fail, and the caller should know why | `T \| SomeError` | must handle it, pass it up, or discard it visibly |
| The program is wrong: a bug, not an input | a trap (`panic("why")` raises one) | cannot continue; fix the code |

In the library, `h[k]` and `"42".to_i` return optionals, `fs.read` and `json.Json.parse` errors, and `xs[9]` on three elements traps.

## Function values

A function value has the type `fn(T): U`; a lambda is a function without a name, `(x) { ... }`, and is passed like any other argument.

```avant
fn apply(xs: Array(Int), f: fn(Int): Int): Array(Int) {
  out: Array(Int) = []
  for x in xs {
    out.push(f(x))
  }
  out
}

fn double(n: Int): Int {
  n * 2
}

fn main {
  a = apply([1, 2, 3], double)                 // a named function
  b = apply([1, 2, 3], (n) { n * n })          // a lambda
  puts(a[2])    // => 6
  puts(b[2])    // => 9
}
```

- `fn(): Int` takes nothing; `fn(Int, String): Bool` takes two arguments; `fn(Int)` returns nothing.
- A bare function name in a value position is that function (`f: fn(Int): Int = double`); another module's is qualified, as at a call (`f = util.double`). When a name means several functions (overloads, or two imported modules' of one name), the expected `fn` type or the module's name picks one.
- The type is invariant: `fn(Int): Int` is not `fn(Int): Int?`.
- An optional function value is `(fn(Int): Int)?` (`fn(Int): Int?` returns an `Int?`), opened like any optional (`if f = cb { f(1) }`, `cb ?? double`); its size is in [What an optional costs](#what-an-optional-costs).
- There is no `==` on function values, and methods are not values.

### Lambdas

`(x) { x + 1 }` is a lambda: a function's parameters and body without `fn` and a name. Its last expression is its result, the result type expected or inferred, including a final `if`/`else` whose branches end in values. A parameter's type, and the lambda's result, are written as in a function (`(a: Int, b: Int): Int { a * 10 + b }`, `(v: Int | String) { ... }`) unless the expected `fn` type gives them; a parameter left unknown is an error. `() { 7 }` takes nothing.

```avant
fn main {
  add: fn(Int, Int): Int = (a, b) { a + b }
  typed = (a: Int, b: Int): Int { a * 10 + b }
  seven = () { 7 }
  puts(add(1, 2))       // => 3
  puts(typed(4, 2))     // => 42
  puts(seven())         // => 7
}
```

- `return` returns from the lambda; when the result is inferred, every `return` and the end give one type (`return` with nothing beside an `Int` end is an error that names both: write the result type, as `(n: Int): Int? { ... }`).
- A postfix `?` in a lambda returns its failure from the lambda, so the result type must hold it: `(): Int | ParseError { parse_age(s)? }`; in a lambda whose result is inferred it is refused with that hint.
- `break` and `continue` in a lambda have no loop of the lambda's to leave: a compile error, unless inside a loop of its own body.
- **When the lambda is a call's only argument**, the call's own parentheses may be dropped: `xs.each (x) { puts(x) }` is `xs.each((x) { puts(x) })`, `users.map (u) { u.name }`, `t.group () { ... }`. **When a call also takes other arguments**, a trailing lambda may follow the closing parenthesis: `fold(xs, 0) (acc, x) { acc + x }` or `app.memory("/messages", schema: s) (cfg) { ... }` (when named arguments or omitted defaulted middle parameters precede it, the trailing lambda binds to a defaulted final `fn` parameter). Neither shorthand is allowed directly in the head of an `if`, `while`, `for` or `switch`, where the `{` begins the statement's body: there, write `if xs.any((x) { x > 3 }) { ... }`.
- An operator or a method after the call applies to its result: `twice (x) { x - 5 }.abs()`, `count (x) { x > 2 } > 1`.
- A block in pipes (`{ |x| ... }`) and a block after a call's closing parenthesis (`f(a) { ... }`) are compile errors whose hint names the lambda form, `(x) { ... }`; a loop whose body leaves its function with `return`, `break` or `?` is a `for` (`for x in xs { ... }`, `for k, v in h { ... }`).

Your own `map`:

```avant
fn map(xs: Array(T), f: fn(T): U): Array(U) {
  ys: Array(U) = []
  xs.each (x) { ys.push(f(x)) }
  ys
}

fn main {
  lengths = map(["a", "bb", "ccc"], (s) { s.size })
  puts(lengths[2])    // => 3
}
```

### Capture

A lambda captures the variables it uses by reference, in a cell both sides share: an assignment on either side is seen by the other.

```avant
fn counter(start: Int): fn(): Int {
  n = start
  () {
    n += 1
    n
  }
}

fn main {
  next = counter(10)
  puts(next())     // => 11
  puts(next())     // => 12

  total = 0
  add = (k: Int) { total += k }
  add(5)
  add(6)
  puts(total)      // => 11
}
```

- A lambda made in a `for` loop gets that iteration's variable: lambdas made in `for i in 0..3` read 0, 1 and 2 (a new cell each iteration, made only when a lambda captures the variable). A name first assigned in a loop body is new at each iteration too.
- A lambda in a method may use `self` and its fields and methods bare; it captures the receiver by value: a class's reference (later changes to the object are seen) or a struct's copy (a write through `self` is an error).
- A parameter's default may be a lambda that reads the parameters before it; one that assigns to them is refused (it would change a copy no one else sees).

```avant
class Scale {
  k: Int = 2

  fn by: fn(Int): Int {
    (n) { n * k }
  }
}

fn main {
  s = Scale.new()
  f = s.by()
  s.k = 10
  puts(f(4))    // => 40
  fs: Array(fn(): Int) = []
  for i in 0..3 {
    fs.push(() { i })
  }
  puts((fs[0])() + (fs[2])())   // => 2
}
```

### Lambdas given to builtins

`each`, `any`, `all`, `find`, `index_of`, `min_by`, `max_by`, `delete_if`, `sort`, `sorted`, `parallel`, `sync.Mutex.with` and `Array(T).new(n, (i) { ... })` take a lambda like any function, and the compiler inlines it as a plain loop. A lambda is a function of its own there too: `return` ends this element's turn (with the lambda's value, for `any`, `all`, a comparator or a building lambda), and `break`, `continue` and a `?` with nowhere to return its failure are compile errors with a hint. To leave the walk or the function early, write a `for`:

| Inside | `return` | `break` |
| --- | --- | --- |
| a lambda (`xs.each (x) { ... }`, your own function's) | returns from the lambda: the next element | a compile error |
| a `for` loop | leaves the enclosing function | leaves the loop |

The parameters of a lambda (including one given to a builtin such as `each`, `map`, or `select`) are scoped to the lambda body and may safely reuse a name already in scope; the outer variable keeps its value untouched after the lambda finishes.

```avant
fn first_big(xs: Array(Int)): Int {
  for x in xs {
    if x > 10 {
      return x                 // leaves first_big
    }
  }
  -1
}

fn positives(xs: Array(Int)): Int {
  sum = 0
  xs.each (x) {
    if x < 0 {
      return                   // skips this element
    }
    sum += x
  }
  sum
}

fn main {
  puts(first_big([3, 12, 40]))   // => 12
  puts(positives([1, -2, 3]))    // => 4
}
```

A lambda whose value is used (`any`, `all`, `sort`, `Array(T).new(n, (i) { ... })`) may end with a value-giving `if`/`else`; for `parallel` and `with`, whose value is the lambda's last expression, a `return` needs the lambda's result type written (`xs.parallel((x): Int { ... })`):

```avant
fn main {
  xs = [3, 1, 2]
  xs.sort (a, b) {
    if a % 2 == b % 2 {
      a < b
    } else {
      a % 2 == 1             // odd numbers first
    }
  }
  puts("${xs[0]} ${xs[1]} ${xs[2]}")   // => 1 3 2
}
```

## Generics

Functions and types take type parameters; each concrete use compiles to its own code, with no boxing or run-time dispatch.

```avant
struct Pair(A, B) {
  first: A
  second: B
}

fn swap(p: Pair(A, B)): Pair(B, A) {
  Pair { first: p.second, second: p.first }
}

fn main {
  p = Pair { first: 1, second: "one" }     // Pair(Int, String)
  q = swap(p)
  puts(q.first)     // => one
  puts(q.second)    // => 1
}
```

### Generic functions

In a signature, a single capital letter that names no type (`T`, `U`, `K`) is a type parameter, undeclared, omitted at a call whose arguments determine it.

```avant
fn first_or(xs: Array(T), fallback: T): T {
  xs.get(0) ?? fallback
}

fn main {
  empty: Array(String) = []
  puts(first_or([7, 8], 0))         // => 7
  puts(first_or(empty, "none"))     // => none
}
```

Any other unknown type name is an error where written: `fn f(x: Strng)` reports ``unknown type Strng (did you mean `String`?)``.

A generic function's body is checked for each set of types it is called with. An error there is reported at the call that brought those types, with the instance and the place in the generic code beside it: `show_all([Q { x: 1 }])`, whose body interpolates each element, says `cannot interpolate Q (in show_all with T = Q, at lib.av:4:20)` at the call. When one generic function calls another, the error is at the outermost call in non-generic code (`in inner with T = Q, called from outer with T = Q`). A library's generic method reads the same way (`t.check_eq(p, q, "x")` on a struct without a text).

A union member may be a type parameter, which takes the argument's other members: `fn first_ok(xs: Array(T | ParseError)): T?` takes an `Array(Int | ParseError)` with `T` as `Int` (and `T?` an `Int?`). Two in one union (`r: T | E`) are split by a bound (`r: T | E: Error`: [Bounds](#bounds)), another argument (`fn or_else(r: T | E, d: T): T`) or a declared result (`e: ParseError? = failure(r)`); otherwise the call says it cannot infer them.

### Generic types

A struct or class declares its parameters, any fresh names (`class Entry(Key, Val)`); each use is its own type and layout (`Box(Int)` is not `Box(String)`), and an unapplied `Box` is an error.

```avant
class Box(T) {
  value: T

  fn initialize(value: T) {
    self.value = value
  }
}

class Link(T) {
  value: T
  next: Link(T)?

  fn initialize(value: T) {
    self.value = value
  }
}

fn main {
  a = Box(Int).new(1)       // written out
  b = Box.new("text")       // Box(String), inferred from initialize's argument
  puts(a.value)             // => 1
  puts(b.value)             // => text

  head = Link.new(1)
  head.next = Link.new(2)
  if n = head.next {
    puts(n.value)           // => 2
  }
}
```

- A struct literal infers its arguments the same way: `Pair { first: 1, second: "x" }` is `Pair(Int, String)`.
- A parameter may take a [bound](#bounds): `class Top(T: Ranked)` takes only a type that opted into `Ranked`, and `Top(Int)` is an error where written.
- A generic class may contain itself (`next: Link(T)?`); a struct, generic or not, may not ([Struct or class](#struct-or-class)).
- `Array`, `Hash`, `Ptr` and `JoinHandle` are built in; they are not generic types you could declare.
- An imported generic type or function takes the using module's types, private ones included (`Box(Point)`, `Box.new(Point { ... })`); another module's private type is unknown as a type argument, an element type (`Array(Hidden)`) or inside a union or function type.

## Interfaces

An `interface` is a set of method signatures (and optional default method bodies) a type opts into by name and a generic function can require: a compile-time contract, not a value (no `Array(Show)`, no vtable). Declaring `const interface` requires every implementing type to be shareable across tasks (such as a `const class` or a value `struct` of shareable fields).

```avant
interface Show {
  fn to_s: String
}

struct Vec2: Show {
  x: Int
  y: Int

  fn to_s: String {
    "(${x}, ${y})"
  }
}

struct Celsius: Show {
  degrees: Int

  fn to_s: String {
    "${degrees} C"
  }
}

fn announce(v: T: Show): String {
  "value: ${v.to_s()}"
}

fn main {
  puts(announce(Vec2 { x: 1, y: 2 }))      // => value: (1, 2)
  puts(announce(Celsius { degrees: 21 }))  // => value: 21 C
}
```

### Opting in

A struct, a class, or a `Ptr` to a C layout opts in by name, never by merely having the methods.

- On the declaration: `struct Vec2: Show`. Several interfaces join with `+`: `struct Vec2: Show + Eq(Vec2)`.
- Later, as a top-level line: `Vec2: Show`, or `Box(Int): Show` for one instance of a generic type; `pub` on it makes importers see it.
- Methods must match the signatures exactly: `Int` is not `Int?`, and a defaulted parameter does not make a shorter signature. A method in an `interface` may carry a default body `{ ... }`; an implementing type inherits it unless it defines its own override, and a default body may call other methods on `self`.
- Builtin types do not opt in (`Array` has no `Show` clause); `Ptr(Point)` can when `Point` is a [C layout](#layouts-and-ptr).

### Bounds

`T: Show` is a bound: the call compiles only for a type that opted in, and the function's copy for it makes ordinary method calls. Two bounds: `T: Show + Eq(T)`; an interface may take type parameters (`interface Eq(T)`).

- The bound is written where the parameter is: after a parameter's type (`v: T: Show`), inside another type (`xs: Array(T: Ranked)`), or on a generic type's parameters (`class Top(T: Ranked)`). After a union it bounds the last member: `r: T | E: Error`.
- `E: Error` takes a type marked `Error`, and settles a union's split: `fn failure(r: T | E: Error): E?` on an `Int | ParseError` takes `E` as `ParseError` and `T` as `Int`.
- A bound by an interface that declares `fn equals(other: T): Bool` (`Eq(T)` below) or `fn compare(other: T): Int` (an order, say `interface Ordered(T)`) lets the body write `a == b`, or `a < b`, `<=`, `>` and `>=`: each type's copy calls its own `equals` (or its derived one) or `compare`.

<!-- check: run -->
```avant
interface Eq(T) {
  fn equals(other: T): Bool
}

struct Id: Eq(Id) {
  n: Int

  fn equals(other: Id): Bool {
    n == other.n
  }

  fn hash(h: Hasher) {
    h.add(n)
  }
}

fn count_of(xs: Array(T), wanted: T: Eq(T)): Int {
  total = 0
  for x in xs {
    if x == wanted { total += 1 }
  }
  total
}

fn main {
  ids = [Id { n: 1 }, Id { n: 2 }, Id { n: 1 }]
  puts(count_of(ids, Id { n: 1 }))    // => 2
}
```

## Modules

A file is a module: `import name` loads `name.av` and brings its `pub` names into scope; the rest is private.

<!-- check: file project=mods file=vec.av -->
```avant
// vec.av
pub struct Vec2 {
  pub x: Int
  pub y: Int

  pub fn length2: Int {
    x * x + y * y
  }
}

pub fn origin: Vec2 {
  Vec2 { x: 0, y: 0 }
}

fn helper: Int {       // private: only vec.av can call it
  1
}
```

<!-- check: run project=mods -->
```avant
// main.av
import vec

fn main {
  v = Vec2 { x: 3, y: 4 }
  puts(v.length2())        // => 25
  puts(origin().x)         // => 0
  puts(vec.origin().y)     // => 0
}
```

The compiler follows one root file's imports (`avant run main.av`) into one program; there is no `module` line, header or build file.

### Import paths

A module's name is its path with dots for slashes: `import http.server` loads `http/server.av`. A directory is not a module; a keyword after a dot is a name (`import http.spawn` loads `http/spawn.av`).

The compiler looks for the file, in order:

1. beside the importing file;
2. in the directory of the file being compiled;
3. under the nearest `avant.toml` above that file (so a file in `tests/math/` can import the project's modules);
4. in each fetched dependency ([Packages](#packages)).

One file found twice is one file; two *different* files for one import, or an import cycle, are errors. The first segment `std` is reserved for the [standard library](#standard-library) (`import std.json`).

### Selective imports

Add `{ Name, ... }` after a module path to bring only specific public symbols into scope unqualified (the module's qualifier remains available for anything else):

<!-- check: run project=mods -->
```avant
import vec { Vec2, origin }

fn main {
  v = Vec2 { x: 3, y: 4 }
  puts(v.length2() + origin().x)   // => 25
}
```

Naming a symbol that does not exist or is private is a compile error.

### Visibility

Names are private to their module unless marked `pub`: functions, types, constants, **methods and fields** alike.

- A private field cannot be read, written or named in a literal outside its module, so such a type is built by its module's functions. A `pub get` field (`pub get id: String`) is readable everywhere but writable (and constructible in a struct literal) only inside its declaring module.
- `pub import` re-exports another module's `pub` surface (`pub import sub` or `pub import sub { Type, fn_name }`), allowing a package facade to expose a single import point. Dependency modules are also namespaced by package name (`import pkg.sub`), preventing module name clashes between dependencies and local files.
- A test or another module sees `pub` names only.
- `fn main` is the entry point and needs no `pub`.
- A C layout's fields are C's, visible wherever the layout is. A [field walk](#the-field-walk) in another module than the type's sees only its `pub` fields.

### Name clashes

Two modules may publish the same name; a *use* that could mean either is an error there: qualify it with the module name.

<!-- check: file project=clash file=alpha.av -->
```avant
// alpha.av
pub fn value: Int {
  1
}
```

<!-- check: file project=clash file=beta.av -->
```avant
// beta.av
pub fn value: Int {
  2
}
```

<!-- check: run project=clash -->
```avant
// main.av
import alpha
import beta

fn main {
  puts(alpha.value() + beta.value())    // => 3
}
```

Nothing wins silently, not even the module's own name:

| Two modules have | A bare use reports |
| --- | --- |
| the same function | `value()`: `ambiguous call to value: alpha.value and beta.value both match; write alpha.value() or beta.value()` |
| a type and a function of one name | `Value` where a type is expected: `Value is a type of alpha and a function of beta: write alpha.Value or beta.Value` |
| the same type | `Token`: `Token is a type of both alpha and beta: write alpha.Token or beta.Token` |
| the same constant | `width`: `width is a constant of both alpha and beta: write alpha.width or beta.width` |

A module importing only one names it bare. Generic types alike: two modules may each declare `Cell(T)` with same-named methods, and `alpha.Cell(Int)` names one.

- Functions with different parameter types still meet as one overload set across modules: `show(7)` and `show("ab")` pick `show_int.show` and `show_str.show` by their arguments.
- A qualified call reaches only that module's `pub` functions. A module may qualify its own names (`main.helper()`).
- A nested module is qualified by its whole name, `http.server.Server`, or by its last name, `server.Server`, as Go's packages are: after `import std.time`, `time.now()` is `std.time.now()`. A local or a field of that name is the local or the field; a module whose whole name it is (`import time` beside `import std.time`) is that module; two imports that end in it (`a.util` and `b.util`) make `util.f()` an error that asks for the whole name.
- A `std` module's functions and types are written only with its name, as Go's are: `import std.fs` gives `fs.read` and `fs.Reader`, never a bare `read` or `Reader`, so a program's own `read` or `class Reader` beside the import is its own and never ambiguous. A bare use of one says so: `read needs its module's name: write fs.read; a std module's functions are not named bare`, `Mutex needs its module's name: write sync.Mutex; a std module's types are not named bare`. A module's main type reads twice (`json.Json`, `regex.Regex`, `time.Time`), as Go's `time.Time` does. The prelude's types (`String`, `Array`, `Hash`, `IoError`, ...) are bare, and a program's own modules keep their bare names. A program may name `IoError` or `ProcessError` without calling anything that gives one; a module that declares its own type of either name uses its own. A module's own name stands for an import that ends in it: a program in `http.av` that imports `std.http` writes `http.listen`.

## Packages

A package is a git repository of `.av` files, named by its git URL (no registry). A project lists its dependencies in `avant.toml`; `avant fetch` clones them into `deps/` and records the exact commits in `avant.lock`.

<!-- check: file project=pkg file=avant.toml -->
```toml
[package]
name = "myapp"
version = "0.1.0"

[dependencies]
greeter = { git = "https://github.com/example/greeter.git", rev = "v1.0.0" }
```

<!-- check: hidden project=pkg file=deps/greeter/avant.toml
[package]
name = "greeter"
version = "1.0.0"
-->

<!-- check: hidden project=pkg file=avant.lock
version = 1

[[package]]
name = "greeter"
source = "git+https://github.com/example/greeter.git#58a9ab1a2db9803a031edf34adb9e16c74f9d126"
rev = "v1.0.0"
-->

<!-- check: hidden project=pkg file=deps/greeter/.git/HEAD
58a9ab1a2db9803a031edf34adb9e16c74f9d126
-->

```sh
avant fetch          # clone the dependencies into deps/, write avant.lock
avant run main.av    # no extra flags: imports find deps/ on their own
```

<!-- check: file project=pkg file=deps/greeter/greeter.av -->
```avant
// deps/greeter/greeter.av, fetched
pub fn greeting: String {
  "hello from greeter"
}
```

<!-- check: run project=pkg -->
```avant
// main.av
import greeter

fn main {
  puts(greeting())    // => hello from greeter
}
```

The manifest is for fetching only: a dependency is source compiled with your program through `import`.

### The manifest

`avant.toml` sits beside your root file: `[package]` names the project; each `[dependencies]` entry has a `git` URL (anything `git clone` reads; a local path is read from the manifest's own directory, so `../greeter` is the same repository wherever you run `avant fetch`) and a `rev` (a full commit SHA, a tag or a branch; a SHA or tag is reproducible). A dependency's name is the directory it gets under `deps/`: letters, digits, `_`, `-` and `.`, not starting with `.`. A dependency may also be its own section:

```toml
[dependencies.greeter]
git = "https://github.com/example/greeter.git"
rev = "v1.0.0"
```

A dependency with no `git`, a duplicate, an unknown key, or a bare version string (`greeter = "1.0"`: no registry resolves it) is an error naming the file and line. A list may span lines up to its closing `]`. Two more sections say what C a package links: `[c]` and `[link]` ([C in a package](#c-in-a-package)).

### Fetch and lock

`avant fetch` (or `avant fetch path/to/project`) clones each dependency and its own dependencies into `deps/`, checks each out at one commit (a detached `HEAD`), writes `avant.lock`, and prints one line per dependency:

```text
fetched greeter 58a9ab1a2db9803a031edf34adb9e16c74f9d126
```

```text
myapp/
  avant.toml      # the dependencies you asked for
  avant.lock      # the exact commits fetch resolved (generated)
  main.av         # your root file
  deps/
    greeter/      # a git checkout of one dependency
      avant.toml
      greeter.av
```

```toml
# avant.lock - generated by avant fetch. Do not edit.
version = 1

[[package]]
name = "greeter"
source = "git+https://github.com/example/greeter.git#58a9ab1a2db9803a031edf34adb9e16c74f9d126"
rev = "v1.0.0"
```

- **Commit** `avant.toml` and `avant.lock`, **not** `deps/`: a fresh clone builds with `avant fetch`, then `avant run main.av`.
- A plain `avant fetch` keeps the lockfile's commit while a dependency's `git` and `rev` are the ones it was fetched with, even if a branch or tag moved; a changed `rev` is resolved again. A commit already in the checkout is not fetched from the network.
- A rev names the remote's branch first, then a tag, then anything else git resolves (`HEAD` is the remote's default branch).
- `deps/` holds only what the lockfile names: fetch removes every other checkout there, saying so (`removed deps/old: no dependency names it any more`). A checkout with its own changes (modified, staged or untracked files) is never moved, replaced or removed: fetch stops, or keeps it and says so.
- A checkout cloned from another source than the manifest's (a patched clone, below) is cloned again from the new one.
- If any dependency cannot be cloned or checked out, fetch prints git's output, exits non-zero and writes no lockfile.
- Fetching needs `git`, looked up on `PATH`; compiling works offline.

### Importing a dependency

A dependency's module is imported by its path from the checkout's root, with no package prefix: `greeter.av` is `import greeter`, `text/loud.av` is `import text.loud`.

A dependency's file imports from its own checkout and the other fetched dependencies, never your program; visibility is as for your files. A module not found in a project with a manifest says what to run:

```text
error[E5000]: cannot find greeter.av next to main.av or in fetched deps (run: avant fetch .)
```

**`deps/` is checked, never trusted as found.** Every compile reads `avant.toml`, `avant.lock` and each checkout's `HEAD`, offline, and refuses a project they do not agree on, each time naming the fix (`run: avant fetch .`):

| When | The compile says |
| --- | --- |
| a dependency is in `avant.toml` and not in `avant.lock`, or no `avant.lock` exists | `avant.toml needs greeter, which avant.lock does not pin` |
| its `rev` or `git` changed since the fetch | `avant.toml asks for greeter at v2.0.0, avant.lock was fetched at v1.0.0` |
| `avant.lock` pins a package no manifest needs any more | `avant.lock pins greeter, which avant.toml no longer needs` |
| a checkout is missing, or is at another commit | `./deps/greeter is at 3f2c…, avant.lock pins 58a9…` |

A directory of `deps/` that the lockfile does not name is not a dependency: its modules are not found (the message names it). Without an `avant.toml` a project has no dependencies.

### Updating and removing

| To | Do |
| --- | --- |
| move one package to a chosen version | change its `rev` in `avant.toml` to the new tag or commit, then `avant fetch` (until then the compile refuses the project) |
| move every branch and tag pin to its current commit | `avant fetch --update` (resolves every rev again, updating each checkout in place, and rewrites the lockfile) |
| remove a package | delete its entry from `avant.toml`, then `avant fetch` (it removes `deps/NAME`) |
| patch a package | clone it, commit the change on a branch, set its `git` to the clone and its `rev` to the branch, then `avant fetch` |

Commit the new `avant.lock`.

### Publishing a package

A package is a git repository with its modules laid out from the root and an `avant.toml` naming it; its own dependencies are declared the same way and fetched for its consumers; its public surface is marked `pub`.

```toml
[package]
name = "greeter"
version = "1.0.0"
```

```sh
git init
git add -A
git commit -m "greeter 1.0.0"
git tag v1.0.0
git push origin main v1.0.0
```

Publishing is pushing to any git host; a new version is a new tag or commit, which consumers take when they update.

### Package conflicts

Each clash is reported, never silently resolved.

- **Two places provide the same module file.** Importing it from your project is a compile error listing the files (`error[E5000]: import shared is ambiguous: ./deps/a/shared.av ./deps/b/shared.av`), with no priority: a `shared.av` beside your root file clashes with a fetched one. Inside a dependency its own module comes first, as in Go and Rust: its `import shared` opens its own `shared.av` whatever the other packages hold, and another package's only when it has none. Two same-named modules cannot both be part of one program yet (`module shared is both ./deps/a/shared.av and ./deps/b/shared.av`). Rename one module or stop fetching one package; to change a dependency's code, patch a clone ([Updating and removing](#updating-and-removing)).
- **One dependency name reaches two commits** (your pin and a dependency's): fetch stops with `avant fetch: dependency greeter resolves to two different commits (...)`; align your pin and fetch again.
- **Two modules publish the same name.** The ordinary [name clash](#name-clashes): qualify the use.

### C in a package

A package that wraps a C library says what it links once, in its own `avant.toml`; a program that uses it links that C only when the root project opts in.

```toml
# deps/redis/avant.toml: the package's own manifest
[package]
name = "redis"
version = "0.2.0"

[c]
sources = [                    # C files the package carries, compiled for "source"
  "c/valkey/src/valkey.c",
  "c/valkey/src/net.c",
]
include = ["c/valkey/include"] # -I for those sources
flags = ["-DNDEBUG"]           # -D, -U, -W, -f, -O and -std= flags only
libs = []                      # system libraries linked either way (-lNAME)
system = ["valkey"]            # linked instead of the sources for "system"
pkg = []                       # pkg-config packages (resolved for flags and libs)
```

```toml
# avant.toml: the root project
[dependencies]
redis = { git = "https://github.com/example/redis.git", rev = "v0.2.0" }

[link]
redis = "source"     # or "system": link the system's libvalkey instead
```

- **Nothing links unasked.** A program that imports a module of a package with a `[c]` section and has no `[link]` choice for it does not compile: `the dependency redis links C code (2 C sources; the system's valkey instead of its sources), and nothing links unless this project opts in: add [link] with redis = "source" ... or redis = "system" ...`. `avant fetch` says it too (`note: redis links C code`). A dependency the program does not import needs no choice. `[link]` is read from the root project's manifest only, and applies to dependencies at any depth.
- **`"source"`** compiles the package's `sources` with its `include` and `flags` (also accepted as `cflags`; `-O2` and `-std=c11` unless the flags choose) and links them with its `libs`; **`"system"`** links its `system` libraries and its `libs` instead. A choice the package cannot serve (`"source"` with no sources, `"system"` with sources and no `system`) is an error that names the other.
- **The compiled objects are cached** under `AVANT_CACHE_DIR`, else `$XDG_CACHE_HOME/avant`, else `~/.cache/avant`, keyed by the C compiler (its path and `--version`), the flags and the contents of the sources and of the headers in their directories and the include directories: another version or another compiler compiles again, the same one links the cached objects.
- Paths are the package's own (relative, no `..`); a library is a name as `-l` takes it (`z` for zlib).
- **`pkg = ["openssl", ...]`** asks `pkg-config --cflags --libs` for the named packages at build time, appending their include paths and linker flags automatically (requires `pkg-config` on `PATH` and the package's `.pc` file installed).
- Your own project's `[c]` needs no `[link]`: its sources and libraries are compiled and linked into every program of the project, instead of `--cc` and `--lib` on each command.

### Package limits

No registry, no version ranges or solving, no build script (a package's C is the sources its manifest lists), one version per dependency name.

## Concurrency

Tasks run on a pool of OS threads: `spawn` starts one, `.parallel` maps a block over an array, channels and mutexes carry what tasks share. The compiler checks what a task captures: sharing a mutable value by accident is a compile error.

```avant
fn fib(n: Int): Int {
  if n < 2 { return n }
  fib(n - 1) + fib(n - 2)
}

fn main {
  h = spawn { fib(27) }                           // one task, on the pool
  fibs = [20, 21, 22, 23].parallel (n) { fib(n) } // one task per element
  puts(h.join() ?? 0)  // => 196418
  puts(fibs[3])      // => 28657
}
```

### Spawn

`spawn { ... }` runs the block as a task and returns a `JoinHandle(T)` (also spelled `sync.Task(T)` when `std.sync` is imported) at once, `T` the block's value: any type, `Void` for a block that ends with a statement or a call that gives nothing. `.join` waits and gives a `T | TaskError`: the block's value or the trap that ended the task ([When a task traps](#when-a-task-traps)), read like any failure (`??`, `?`, an if-assign, `else e`); a second join gives the same. Handles are ordinary values: an array of them waits for many.

```avant
fn work(id: Int): Int {
  id * id
}

fn main {
  handles: Array(JoinHandle(Int)) = []
  for i in 1..5 {
    id = i
    handles.push(spawn { work(id) })
  }
  total = 0
  for h in handles {
    total += h.join() ?? 0
  }
  puts(total)    // => 30
}
```

A `?` in the block ends the task with the failure, as it returns one from a function: the block's value is then `T | E` (`T?` for a `nil`), and the join gives `T | E | TaskError`.

```avant
fn parse_port(s: String): Int? {
  n = s.to_i()?
  if n < 1 || n > 65535 {
    return nil
  }
  n
}

fn main {
  h = spawn { parse_port("8080")? + 1 }
  puts(h.join() ?? 0)                         // => 8081
  bad = spawn { parse_port("http")? + 1 }
  puts(bad.join() ?? 0)                       // => 0
  name = spawn { "task ${1 + 1}" }
  puts(name.join() ?? "")                     // => task 2
}
```

- A value the block captures is copied when the task is sent ([What may cross a task](#what-may-cross-a-task)); the block cannot assign a captured variable. Its value goes back by the join whatever its type: the task made it or captured it, and nothing else holds it once the join returns.
- **A task completes when its block and every task it spawned have ended.** A task spawned inside a task, or inside a `.parallel` body, counts in it: the worker goes back to the pool when the block ends, and the join returns once the last of them has ended. So a join guarantees that every array the task captured, directly or through the tasks it spawned, is thawed; a value received through a channel does not.
- A captured `Array` is shared for reading and frozen, for the block and the sender, from the `spawn` until the task ends, with the tasks it spawned (not the join: a dropped handle does not keep it frozen), at every level of an array of arrays; `.parallel`'s input and its block's captured arrays are frozen while its bodies run. A change through the captured name is a compile error; through another path (another name, a function it is passed to, a field holding it) it stops the program with status 1, naming the operation (`push`, `pop`, `clear`, `fill`, `sort`, `reverse`, `reserve`, `delete_if`, `insert`, `delete_at`, `concat`, `shuffle` or an element store) and its file and line: `avant runtime: push on an array a running task reads: … at main.av:12:5`. Cost: none without `spawn` or `.parallel`; otherwise one compare per element store, `clear` and call of a mutator that may change the size or order (`push`, `pop`, `fill`, `sort`, `reverse`, `reserve`, `insert`, `concat`).
- A captured `Hash` (and a `Set`) follows the same rule: shared for reading and frozen until the task ends, at every level of a hash of arrays or an array of hashes. A store (`h[k] = v`), `delete`, `clear`, `inc` or a `Set`'s `add` through the captured name is a compile error; through another path it stops the program, naming the operation (`a store`, `delete` or `clear`): `avant runtime: a store on a hash a running task reads: …`. Cost: one test per runtime call that changes a hash, in every program; the count takes padding the hash already had, so a hash is no larger.
- **A task that is never joined costs nothing once it ends.** The runtime frees its own record of the task when the task is done and no join is waiting; the handle, which holds the value and the trap for any later join, is collected like any value. A server that spawns a task per request without joining it keeps flat memory.
- `.join` and `.parallel` work inside a task, written in the block or reached through a call: a joined task that no worker has taken yet runs on the joining worker, as do the `.parallel` bodies still queued, and the caller waits for the rest giving its place in the pool back, as a task waiting on a channel does ([The thread pool](#the-thread-pool)). So a recursive split (spawn one half, compute the other, join) needs no more threads than the pool's count. A task that joins a task waiting on a channel only it would send to still waits for good, as anywhere.

### When a task traps

A trap in a spawned block (an index out of bounds, an overflow, a division by zero, an `expect` on `nil`, a change to a frozen array or hash, …) ends that task; the program and the pool go on. The trap is printed to standard error when it happens, joined or not (`avant runtime: index 7 out of bounds …`); the task's stack is dropped without unwinding (the collector frees what it left), and `join` gives a `TaskError`: `what` is the trap's text, `site` its `FILE:LINE:COL` (empty when the trap names its function instead), `"${e}"` prints both.

```avant
fn main {
  h = spawn {
    xs: Array(Int) = []
    xs.pop().expect("xs has an element")
  }
  v = h.join() else e {
    puts(e.what)    // => xs has an element
    return
  }
  puts(v)
}
```

What the task shared is left safe:

- A `Mutex` the task held in `with` is **poisoned**, its value maybe half-changed: every later `with` on it traps with `sync.Mutex.with on a poisoned mutex: …`. `m.poisoned()` tells; `m.try_with (x) { … }` gives the block's value or, without running the block, a `MutexError` (type `T | MutexError`, or `Void | MutexError` for a block without a value). It heals by `recover: f`, `m.recover(v)` or `m.clear_poison()` ([Channel and Mutex](#channel-and-mutex)).
- Each `Channel` the block captured is closed, which wakes a task waiting on it in `recv` or `send`.
- Each `Array` and `Hash` the block captured is thawed, as at the task's normal end.

A trap in a `.parallel` body ends that body (it is printed when it happens, and what the body held is given back as above); the other bodies run to their end, and then the `.parallel` traps in its caller, naming how many bodies trapped and the trap of the first of them by element (the lowest index, whichever trapped first in time, so the message is the same at every run): `avant runtime: .parallel: 2 of 8 bodies trapped; the first: index 9 out of bounds …`. In a task that ends the task, whose join gives it; on the main thread it ends the program.

These traps still end the program: inside a C callback, on the main thread outside an `std.http` handler (a handler's trap fails its request: [HTTP server](#http-server)), the runtime's own stops (the heap limit, the collector's checks), and a [stack overflow](#traps).

### Parallel

`items.parallel (item) { ... }` runs the block once per element, on the pool, and returns an `Array` of the results **in input order**. The caller waits outside the pool; inside a task it runs the bodies still queued itself ([Spawn](#spawn)). A `?` in the body makes that element the failure, as in a `spawn` block: the result is an `Array(T | E)`.

```avant
fn main {
  words = ["a", "bb", "ccc"]
  suffix = "!"
  loud = words.parallel (w) { "${w}${suffix}" }
  puts(loud[2])      // => ccc!
}
```

The block takes one parameter; the statement form `parallel { }`, without a receiver, is not built.

### Channel and Mutex

`sync.Channel(T)` passes values between tasks and `sync.Mutex(T)` guards one shared value, for any type `T`; both are in `std.sync`.

```avant
import std.sync

fn main {
  hits = sync.Mutex(Int).new(0)
  handles: Array(JoinHandle(Void)) = []
  for i in 0..4 {
    handles.push(spawn {
      for j in 0..1000 {
        hits.with (n) { n += 1 }
      }
    })
  }
  for h in handles {
    _ = h.join()
  }
  puts(hits.with (n) { n })    // => 4000
}
```

- `sync.Mutex(T).new(value)` holds `value`. `m.with (x) { ... }` runs the block under the lock, `x` naming the guarded value (assigning `x` changes it); as a value, the call gives the lambda's last expression. `return` ends the lambda (its value needs the result type written, `m.with((x): Int { ... })`); a `?` ends it too when the written result type holds the failure, which becomes the call's value (`m.with((x): Int | ParseError { x += parse(s)?; x })?` passes it on: inside a `spawn` block, to the join); `break` and `continue` have nowhere to go in it; every way out releases the lock.
- **Leaving early keeps the changes made so far** (only a trap poisons), unchecked by the compiler: leave only where the guarded value is whole, after the update (`n += 1`, then `return`) or before it (`if q.size == 0 { return nil }`, then the change).
- **A poisoned mutex heals** ([When a task traps](#when-a-task-traps)) by one of three operations, each under the lock:
  - `sync.Mutex(T).new(value, recover: f)`: a `with` or `try_with` that meets the poison, on whichever task, calls `f()`, makes its result the guarded value, clears the poison and runs the block. `f` is a named function or a lambda written there (`recover: () { Stats.new() }`), whose captures are plain values (a number, `Bool`, `String`, an enum, or a struct, optional or union of those), copied when the mutex is made: `recover: () { Stats.new(size) }` rebuilds with `size` as it was at the call, whatever is assigned to `size` later, and a captured class, `Array`, `Hash`, `fn`, `Channel` or `Mutex`, or a function value from a variable, is refused, since the rebuild runs on whichever task meets the poison; a trap inside it is an ordinary trap and leaves the mutex poisoned. `f` costs a lock nothing until it meets the poison; without `recover:`, a poisoned lock traps.
  - `m.recover(value)` replaces the value and clears the poison; it takes `value` as `sync.Mutex(T).new(value)` does (a new value, or a local variable it consumes).
  - `m.clear_poison()` keeps the value as the trapped task left it: for a value whose every state is valid.

```avant
import std.sync

fn fresh: Array(Int) {
  [0, 0, 0]
}

fn main {
  counts = sync.Mutex(Array(Int)).new([0, 0, 0], recover: fresh)
  h = spawn {
    counts.with (c) {
      c[0] += 1
      c[7] += 1                          // traps: the task ends, the mutex is poisoned
    }
  }
  _ = h.join()
  puts(counts.poisoned())                  // => true
  total = counts.with (c) { c.sum() }      // fresh rebuilds the value first
  puts(total)                            // => 0
  puts(counts.poisoned())                  // => false
}
```

- **Nothing the lock guards leaves the block.** The guarded value and every reference reached from it (a field, an element, a name bound to one) may be a receiver (`b.items.push(x)`, `b.n += 1`) or an operand with a plain result (`b.n`, `b.items.size`, `"${b}"`), never an argument, a stored value or a captured name. It may be stored only into the guarded value itself (`b.root = b.root.left`) or into a name the block declares (`node = b.head`, a `for` variable over `b.items`), which follows the same rule. A plain or shareable value (a number, `Bool`, `String`, `Bytes`, a `const class` including one with frozen `Array` or `Hash` fields, a shareable `fn`, a struct or optional of those, a `Channel` or `Mutex`) is safe to leave the lock and goes anywhere; the block's value, when used, must be one, a clone (`m.with((h) { h[id].clone() })`: a deep copy no reference from the guarded value reaches, `nil` when the key is absent), a freshly-built local container or object declared inside the block (`out: Array(String) = []; for k in b.keys { out.push(k) }; out`), or another new object built from such values (`m.with((h) { Summary.new(h.size) })`, `[h.n, h.m]`).
- **What a `Mutex` may guard.** The block may call methods of the guarded class, or of any class it holds (`b.inner.add(c)`), with outside values, under the lock; so `sync.Mutex(T)` is accepted only when no method of `T`, or of any class or struct `T` holds through fields, elements and members, keeps an outside reference or hands out its own:
  - a parameter that can hold a reference is never stored (into a field, an element, a hash, an array by `push`, `insert`, `fill` or `concat`, or a new object), passed to a function or another type's method, or returned; reading it (`self.n == other.n`) and building new values is allowed;
  - `self` and what it reaches are stored only into the object itself (`self.root = self.root.left`, `self.head = Node.new(v, self.head)`) and passed only to those same classes' methods;
  - `initialize` is not read: its object is new, and a constructor's arguments are checked at the call;
  - the error names the mutex, class, method and store: `Mutex(Box) (at app.av:16:17): Box.add stores a parameter's reference (or a value reached from one) into an array (push); …`.
- **Nothing from outside comes in.** A value stored into the guarded value (`b.child = c`, `b.items.push(c)`) must be new (a constructor call or literal whose parts are new or plain, or a clone: `h[s.id] = s.clone()`), already reached from the guarded value, or plain.
- **`sync.Mutex(T).new(v)` consumes `v`** when `T` is not plain: pass a new value (`sync.Mutex(Box).new(Box.new())`, `sync.Mutex(Array(Int)).new([])`) or a local variable, unusable after the call by source order, not paths (a use in the other branch of an `if`, or after a `return` that follows the call, is refused too: declare the value in the branch that gives it to the mutex); a field, an element, a parameter or a call's result is refused. Before the call, the local is used only as the guarded value is inside `with` (a receiver or plain operand: `b.n = 5`, `b.items.push(Item.new())`), holds only new values, and no other name holds a reference reached from it, even one no longer used (`inner = b.inner` is refused: write `b.inner.n += 1`); the call is not in a loop or a block (another mutex's `with` among them) the variable was declared outside of (declare it inside, or pass `Box.new()`).

A channel hands values from one task to another:

```avant
import std.sync

fn main {
  jobs = sync.Channel(Int).new(4)          // buffered: four values may wait
  producer = spawn {
    for i in 1..6 {
      jobs.send(i * i)
    }
    jobs.close()
  }
  total = 0
  for v in jobs {                       // until the channel is closed and empty
    total += v
  }
  _ = producer.join()
  puts(total)    // => 55
}
```

- `sync.Channel(T).new()` is a rendezvous channel (a send waits for its receive); `sync.Channel(T).new(n)` buffers `n` values. `send(value)` returns whether the value went in; `recv()` returns `T?`, `nil` once the channel is closed and empty, so `for v in ch { ... }` receives until then; `close` closes.
- `sync.Semaphore.new(permits)` is a shareable counting semaphore (`acquire()`, `try_acquire()`, `acquire_timeout(timeout_ms)`, `signal(count = 1)`, `available()`) and `sync.WaitGroup.new()` is a shareable countdown barrier (`add(delta = 1)`, `done()`, `wait()`, `wait_timeout(timeout_ms)`), both built on Avant's runtime gates and safe to capture across `spawn` tasks and `std.http` handlers.
- A `send` on a closed channel returns `false` at once, buffered or not, full or not; a waiting send returns `false` when the channel closes, its value not received. Values sent before the close stay to be drained. A program that closes only after its last send can ignore the result (`ch.send(v)` as a statement).
- A sent value follows the `spawn` capture rule ([What may cross a task](#what-may-cross-a-task)), except that an `Array` is copied at every level, so each side owns its own. `T` may be any type: a channel can carry channels (a reply channel per request) or mutexes.
- A `Channel` or `Mutex` holds no memory outside the object: make as many as you like.

#### Channel timeouts and non-blocking operations

When a task cannot block forever, `try_send` / `try_recv` return immediately without waiting, and `send(value, timeout_ms)` / `recv(timeout_ms)` wait at most `timeout_ms` milliseconds:

```avant
import std.sync

fn main {
  ch = sync.Channel(Int).new(1)
  puts(ch.try_send(10))         // => true
  puts(ch.try_send(20))         // => false
  puts(ch.recv(50) ?? -1)       // => 10
  puts(ch.try_recv() ?? -1)     // => -1
  puts(ch.recv(10) ?? -1)       // => -1
}
```

| Call | Result | Behavior |
| --- | --- | --- |
| `ch.try_send(v)` | `Bool` | sends immediately if there is buffer room or a waiting receiver; otherwise returns `false` |
| `ch.try_recv()` | `T?` | receives immediately if a value is ready; otherwise returns `nil` |
| `ch.send(v, timeout_ms)` | `Bool` | waits up to `timeout_ms` ms for space or a receiver; returns `false` on timeout or close |
| `ch.recv(timeout_ms)` | `T?` | waits up to `timeout_ms` ms for a value; returns `nil` on timeout or when closed and empty |

### Choosing a tool

| You have | Use | Why |
| --- | --- | --- |
| an array, and the same independent work for each element | `.parallel` | one line; results come back in order; nothing to join |
| a few different jobs to run beside the main one | `spawn` and `.join` | each task has its own code and its own result |
| a stream of values from producers to consumers | `sync.Channel(T)` | hand-off without shared state; `recv` ends the loop when the channel closes |
| one value several tasks update (a counter, a table) | `sync.Mutex(T)` | the value is read and changed under its lock |
| work too small to be worth a thread (a few microseconds per item) | nothing: a plain loop | a task costs a thread hop; measure first |

### What may cross a task

What a `spawn` or `.parallel` block captures is checked at compile time:

| A captured value that is | Crosses as |
| --- | --- |
| an integer, a `Bool`, a `Float64` | a copy |
| a struct whose every field is a value of the rows above but an `Array`, a `Hash` or a class (a number, a `String`, a `Channel`, a `Mutex`, ...) | a copy; a `Channel` or `Mutex` in it is shared, as one captured alone is |
| a `String` or `Bytes` | a shared pointer: it is immutable, and both tasks keep it alive |
| an `Array` whose elements may cross | shared for reading and frozen until the task ends ([Spawn](#spawn)); a `send` copies it |
| a `Hash` or `Set` whose keys are plain values (the rows above but an `Array`) and whose values may cross | shared for reading and frozen until the task ends ([Spawn](#spawn)); a `send` refuses it, and an `Array` holding one (a send copies arrays only) |
| a `Channel` or a `Mutex` (`std.sync`) | shared: that is their purpose |
| a [`const class`](#immutable-classes-const-class) | shared without copy or lock: its fields never change after `initialize` |
| a `fn` closure whose every captured value is itself shareable (immutable values, `const class`, `Channel`, `Mutex`) | shared: safe to pass to `spawn`, `.parallel`, channels, and HTTP handlers |
| a class whose every field is a `Channel` or a `Mutex`, none assigned after `initialize` | shared, as the handles it holds are; a field assigned anywhere else refuses the crossing |
| a class instance held by a local variable whose every value is new (a constructor call, a literal or a clone), captured by `spawn` | **moved** into the task: the reference is handed over, no copy; the sender cannot use the name afterwards (refused at compile time), nor capture it in another lambda, keep another reference to it, or spawn it in a loop it was declared outside of; its class's methods may not keep a reference from outside or hand out their own (the rule of [what a `Mutex` may guard](#channel-and-mutex)); a parameter, a field or a call's result is refused (capture its `clone()`) |
| a `Ptr` to a C layout or an opaque C type, or a struct holding one | shared, only in the module whose `lib` block declares that type (a package's C handles among its own tasks; their thread-safety is the C library's); refused anywhere else, and a `Ptr(Void)` or a pointer to a C scalar never crosses |
| a mutable class instance otherwise, a `fn` capturing mutable state, a `JoinHandle`, a struct holding one, or an `Array` or `Hash` of those | **refused**: it is not copied, and sharing it would be a race (an `Array(Box)` shared for reading still hands each task the same `Box` objects); `.parallel` and an HTTP handler never take a class by move, since every body or request would share it |

A mutable object reaches another task only inside a `Mutex`, moved into the task that alone uses it, or as the results of `.parallel`. A module [constant](#constants) is not captured: any task reads it in place, without a lock, since its value never changes at any depth.

```avant
class Job {
  pub items: Array(Int) = []
}

fn main {
  job = Job.new()
  job.items.push(4)
  h = spawn {
    job.items.push(5)          // the task's own object now
    job.items.size
  }
  puts(h.join() ?? -1)         // => 2
}
```

### The thread pool

The pool runs at most `N` tasks at once, its size; further tasks queue. `N` is the number of CPUs the process may use (its affinity: all online processors, or those `taskset`, `numactl` or a container's cpuset leave it; a cgroup's CPU quota is not read), unless one of these sets it:

- `--avant-threads=N` on **your program's** command line, `N` from 1 to 1,024. The runtime takes it out before `process.args()` sees it; a bare `--avant-threads` or a bad value stops the program before `main` with one line on standard error and status 1 (`avant runtime: --avant-threads=0: the thread pool's size is --avant-threads=N, N from 1 to 1024`). Every other argument, `--threads` included, is the program's. After a literal `--` nothing is taken.
- `sync.set_pool_size(n)` from `std.sync`, for a program with its own option (a `--threads`, a config file); `sync.pool_size()` reads the size.

<!-- check: run args=--threads,2 -->
```avant
import std.sync
import std.process

fn main {
  args = process.args()
  if args.size >= 3 && args[1] == "--threads" {
    sync.set_pool_size(args[2].to_i() ?? 1)
  }
  puts(sync.pool_size())                   // => 2
  squares = [1, 2, 3, 4].parallel (x) { x * x }
  puts(squares[3])                         // => 16
}
```

The size is fixed when the pool starts, at the first `spawn` or `.parallel`, or when `http.listen` without `loops:` takes it as its count of event loops ([HTTP server](#http-server)). A `sync.set_pool_size` after that, or with `n` outside 1 to 1,024, traps (`set_pool_size(3) after the thread pool's size was fixed: …`): a program never runs on a size it did not get. Call it at the start of `main`; it replaces a size given by `--avant-threads=N`.

A task waiting in a channel's `recv` or `send`, or for a `Mutex`, stops counting as running, so a queued task may start, on a free pool thread or a new one, up to 1,024 threads (or `N`, if larger): two consumers waiting in `recv` with `--avant-threads=2` do not block a producer spawned after them. The standard library's waits do the same: a child process's (`process.run`, `process.output`, `output_into`, a signal's `recv`), a file's or a pipe's (`fs.read`, `fs.write`, `fs.append`, `fs.open`, `read_line`, `fs.walk`), `time.sleep_ms`, and the HTTP and WebSocket clients' (the connect and its host lookup, the request's round trip, `recv`, the handshake, `close`): with `--avant-threads=2`, three tasks each waiting for a child process that waits for a file a fourth task writes all end. A task serving an HTTP server gives its run back for the whole `serve`, and the handlers its thread runs meanwhile run outside the pool's count, as every other event loop's do. A task whose wait ends goes on once fewer than `N` tasks run. Past the thread limit, the runtime says so once on standard error (`avant runtime: tasks are queued while the pool's 1024 threads are all taken, …`) and queued tasks wait for a free thread.

The system may refuse a thread (a process limit such as `ulimit -u`, a container's `pids.max`, no memory for its stack). If the pool cannot start its first thread, the program stops like a trap (`avant runtime: cannot start a thread for the task pool: Resource temporarily unavailable`, status 1; in an HTTP handler, its request fails). If it has threads already, it goes on with them: the runtime says so once (`avant runtime: the task pool cannot start another thread (…); it goes on with its 2 threads, …`), a queued task waits for a free thread as past the thread limit, and a new thread is tried again the next time one is needed. If every thread the pool has then waits on a task that only a new thread could run (tasks that each wait for all of them, more than the pool's threads), the program could wait for good: while new threads are refused, a watchdog looks at the pool, asks for the thread again, and when no task has ended and no thread has woken for a minute, every thread waiting in a channel, a `Mutex` or a join (none running, none in a `fun blocking` call) with a task queued, it stops the program like a trap (`avant runtime: the task pool cannot start another thread (Resource temporarily unavailable), and every one of its 2 threads has waited for 60000 ms with a task queued that only a new thread could run: …`, status 1). The same watchdog watches the pool at its thread limit, where the tasks wait for more tasks than the limit lets run (`avant runtime: the task pool has reached its limit of 1024 threads, and every one of them has waited for 60000 ms …`). `AVANT_POOL_WATCHDOG_MS` sets its time in milliseconds (100 to 86,400,000; `0` turns it off): a program whose tasks all wait, that long, for its main thread to give them work while the system refuses threads would be stopped by it.

## Memory

Allocate with `Type.new()`, literals and `push`; there is no arena or bump allocator, nothing is freed by hand, and no program needs a setting from this section.

### The collector

The collector is a precise, generational Immix: new objects go to a young generation, collected by copying the survivors into a mature space of Immix blocks, which is collected less often and defragmented during full collections. In every build mode it knows exactly which values are references, so nothing is kept alive by accident. Objects may move; only C can observe it ([Strings in C memory](#strings-in-c-memory)).

Structs live inline in their holder and optional references are plain pointers ([What an optional costs](#what-an-optional-costs)), so idiomatic code allocates less than a class-only equivalent.

### What allocation costs today

Allocation-heavy code is where Avant is weakest:

- **Many small objects.** A class instance is allocated inline (a compare, a store, the header, the zeroing) and a young collection touches only survivors, but many small live objects cost more time and memory than C's arena: `Binarytrees::Arena` is at 1.15× the best time and 1.17× the best memory.
- **A large structure that all stays alive** (a big tree, a long list, a graph built once). With one thread, after two young collections in a row that keep nearly everything, the collector promotes each full young budget where it lies, without tracing or copying it; with several threads it still traces it (dense young blocks are aged in place, not copied). Either way it takes more memory than a hinted build ([Collection hints](#collection-hints)).
- **A large live heap.** A full collection traces everything alive: its cost grows with the live data, not the garbage.

`Binarytrees::Obj` and `Calculator::Ast` carry hints in their LangArena source ([Reading these numbers](BENCHMARKS.md#reading-these-numbers)). Here they are with the hints removed and nothing else (`bench/valk-gc/trees/`, the tasks' sources before the corrections of [LangArena](#langarena)), built by release 0.46.0 and measured on the LangArena server on 2026-11-17 (`--release --cpu=v3`, median of 5 rounds); the other languages' rows are the LangArena table's (2026-11-14):

| Program | Avant | Fastest other | Smallest other |
| --- | ---: | ---: | ---: |
| `Binarytrees::Obj` with hints | 1.108 s, 67.6 MB | 2.925 s (Crystal) | 66.5 MB (C, Clang) |
| `Binarytrees::Obj` without hints | 2.882 s, 114.3 MB | 2.925 s (Crystal) | 66.5 MB (C, Clang) |
| `Calculator::Ast` with hints | 1.185 s, 8.1 MB | 1.333 s (Crystal) | 10.5 MB (C, GCC) |
| `Calculator::Ast` without hints | 1.541 s, 17.4 MB | 1.333 s (Crystal) | 10.5 MB (C, GCC) |

Unhinted, `Binarytrees::Obj` is faster than Crystal, the fastest other (2.882 s to 2.925 s), and 2.1 to 2.4× faster than C, Rust and Go (6.05 to 6.85 s), at 1.72× C's (the smallest) memory: 1.09× Go's 104.7 MB, below Crystal's 117.9 MB. Unhinted, `Calculator::Ast` is 1.16× Crystal's time (Rust 1.640 s, Go 2.132 s, C 2.739 s are slower) at 1.66× the smallest memory, below Rust, Crystal and Go (19.1 to 25.8 MB). Both trail Crystal or Go (`Binarytrees::Obj` Go's memory, `Calculator::Ast` Crystal's time): defects, like the rows in [Where Avant loses](BENCHMARKS.md#where-avant-loses). Until this improves:

- keep small values in structs: a struct allocates nothing;
- reuse a `Buf` or an array, with `clear`, instead of making one per iteration;
- use the `_into(buf)` calls of the standard library;
- hint where a structure is built and dropped whole.

### Collection hints

`std.gc` holds two hints for a large structure that stays alive while it is built, then is dropped whole: the shape the collector handles worst.

```avant
import std.gc

class Tree {
  left: Tree?
  right: Tree?
}

fn build(depth: Int): Tree {
  t = Tree.new()
  if depth > 0 {
    t.left = build(depth - 1)
    t.right = build(depth - 1)
  }
  t
}

fn count(t: Tree): Int {
  n = 1
  if l = t.left { n += count(l) }
  if r = t.right { n += count(r) }
  n
}

fn main {
  nodes = 0
  gc.hold {
    nodes = count(build(16))     // everything stays alive until counted: collecting meanwhile is wasted work
  }
  gc.collect()                   // and now it is all dead
  puts(nodes)                    // => 131071
}
```

- **`gc.hold { ... }`** is a statement: this thread starts no collection during the block; one that falls due inside runs when the block ends. A hold whose own allocations pass `AVANT_HEAP_MAX_MB` stops the program with `heap limit in a gc.hold block: its own allocations passed AVANT_HEAP_MAX_MB (in MODULE/FUNCTION)`. The hold ends on every way out (the block's end, `return`, `break`, `continue`, a `?` that returns); holds nest as one. Other threads still collect, so a hold never makes another thread wait.
- **`gc.collect()`** is a complete collection: when it returns, every object nothing reaches is freed, however young or old. It is a young collection, cheap, when the collector can prove no old object died since its last full collection (no reference to an old object was removed from an object or a local, and nothing became old), otherwise a full one, tracing everything alive. Inside a hold it runs when the hold ends; with `AVANT_NURSERY=0` or more than one thread it is always full.
- **`gc.finalize(obj, () { ... })`** and **`gc.unfinalize(obj)`** provide an opt-in leak-prevention safety net for C-backed handles: `gc.finalize` registers a `fn(): Void` cleanup closure on a class instance `obj` that runs outside the stop-the-world pause after `obj` becomes unreachable and is collected (capture only the raw C handle/ID, never `obj` itself); call `gc.unfinalize(obj)` in `.close()` so explicit cleanup never runs twice.
- Put the end of a hold where the structure is dead, and `gc.collect()` where it dies.
- `gc` names these forms in a module that imports `std.gc`, unless a local or a field takes the name; without the import, `gc.hold` is an error. Under `AVANT_GC_STRESS=1` a hold is inactive, so a stress run checks the code inside it like any other.

### Collector settings

Each setting is an environment variable read once at start: a switch is `1` (on) or `0` (off), a size a whole number; any other value is reported on stderr and ignored.

| Variable | Default | Effect |
| --- | --- | --- |
| `AVANT_HEAP_MAX_MB` | `0` (no limit) | the heap limit in MiB; a program that passes it stops with status 1 and `heap limit: the live heap needs more than AVANT_HEAP_MAX_MB=N MiB`, as one stops when the system gives the collector no memory (`out of memory …`) |
| `AVANT_YOUNG_MB` | `0` (adaptive, 4 to 32 MiB) | a fixed budget for the young generation, in MiB |
| `AVANT_NURSERY` | `1` | `0` turns the young generation off: full, non-moving collections only |
| `AVANT_GC_DEFRAG` | `1` | `0` turns off defragmentation of the mature space |
| `AVANT_GC_PROOF` | `1` | `0` makes every complete collection (`gc.collect()`) a full one, even when the collector can prove that only young objects can have died |
| `AVANT_HEAP_RESERVE_GB` | `64`, or a quarter of an address-space limit (`ulimit -v`) | the address space reserved for the heap, in GiB (halved automatically if the OS refuses, down to 256 MiB; refused there, the program stops before `main` with status 1: `cannot reserve the heap's address range`; a heap that fills the range stops the program with status 1: `heap reservation exhausted`) |
| `AVANT_GC_STATS` | `0` | `1` prints one line of collector statistics on stderr at exit |
| `AVANT_GC_VERIFY` | `0` | `1` runs the collector's self-checks (slow; for debugging the runtime) |
| `AVANT_GC_STRESS` | `0` | `1` collects before every allocation (very slow; for testing) |

The useful two: `AVANT_HEAP_MAX_MB` to cap a service, `AVANT_GC_STATS` to see what the collector did.

## C interop

Declare C functions in a `lib` block and call them through its name; the standard library uses this for PCRE2, SQLite, OpenSSL, and the built-in runtime helpers.

```avant
lib c {
  fun abs(n: Int32): Int32
  fun getenv(name: String): String?
}

fn main {
  puts(c.abs(-5))                                    // => 5
  puts(c.getenv("AVANT_SURELY_NOT_SET") ?? "unset")  // => unset
}
```

### Declaring C functions

A `lib NAME { ... }` block holds `fun` declarations (`fun` for a C function, `fn` for an Avant one), called through the lib's name (`c.abs`). Hand-written and generated bindings ([avant bind](#avant-bind)) share the grammar; there is no `extern`.

- A `String` argument is passed as a `char *` to its bytes, terminated: a long slice that ends its string's bytes is passed in place, any other slice as a copy for the call.
- A string C gives the program (a `String` result, a `String` field of C memory or of a struct C returns, a callback's `String` argument) is copied on the way in: C may change or free its memory afterwards.
- A `String?` result is a `char *` that may be NULL, read as `nil` (passing `nil` passes NULL); a `String` result that is NULL traps, naming the function (`avant runtime: C function c.getenv returned NULL for String (declare String?)`).
- A `fun` signature's only unions are optional references, one pointer with `nil` as NULL: `String?`, `Bytes?`, `Ptr(T)?` (the nullable C pointer, [Layouts and Ptr](#layouts-and-ptr)), and an array, a hash, a `Buf` or a class with `?`. Any other union (`Int?`, `Int | String`, a tag and a payload where C has one word) is a compile error there.
- An `Array` (or a `Hash`, a `Buf`) passed to C is the value itself, not a copy: C may change it, except an array or a hash a running task reads ([What may cross a task](#what-may-cross-a-task)) or a [constant](#constants) holds, which C must leave as it is; the runtime's own C functions that write an array or a hash trap on such a value, as Avant code does.
- One C function may be bound in several `lib` blocks (a program's own beside a library module's, such as `std.sync`'s) when each declares the same signature; each call goes through its own binding. Another signature is a compile error naming the first binding (`C function avant_chosen_threads is already bound as pool_rt.avant_chosen_threads(): Int in std.sync; a second binding of it must declare the same signature, not (): Int32`).
- The runtime's own C functions (`avant_c_str`, `avant_alloc_slow`, every entry the compiler calls) are reserved: a `fun` of that name is a compile error (`C function avant_c_str is reserved: ...`).
- A C function that answers through a pointer (`int *out`, `natsMsg **msg`) takes `&x`, the address of a local: C writes it during the call, and afterwards `x` holds what C wrote (`msg: Ptr(Msg)? = nil`, then `nats.natsMsg_Create(&msg, ...)`). `x` is a local whose type is the parameter's pointee (`Int32` for `Ptr(Int32)`, `Ptr(Msg)?` for `Ptr(Ptr(Msg)?)`; a narrow pointee such as `Ptr(UInt8)` takes an `Int`, range-checked on the way in); `&x` is only a `fun` argument, never a field, an element or a value, so C never holds the address of anything the collector moves.
- A C function that may wait (a driver's request, a read of a socket, a sleep) is declared `fun blocking NAME(...)`, or inside a `blocking { }` group of the `lib`: [Blocking calls](#blocking-calls).
- C++ is reached only through `extern "C"` functions.

```avant
lib m {
  fun frexp(x: Float64, exp: Ptr(Int32)): Float64
}

fn main {
  e: Int32 = 0
  f = m.frexp(48.0, &e)
  puts("${f} ${e}")     // => 0.75 6
}
```

### C types

Every C scalar type has an exact name at the boundary.

| C | In a `fun` or a layout | In Avant code it is |
| --- | --- | --- |
| `int`, `int32_t` | `Int32` | `Int32` |
| `unsigned int`, `uint32_t` | `UInt32` | `UInt32` |
| `long`, `long long`, `int64_t` | `Int` | `Int` |
| `unsigned long`, `uint64_t`, `size_t` | `UInt64` | `UInt64` |
| `double` | `Float64` | `Float64` |
| `bool` | `Bool` | `Bool` |
| `signed char`, `int8_t`; `short`, `int16_t` | `Int8`; `Int16` | `Int` |
| `unsigned char`, `uint8_t`; `unsigned short`, `uint16_t` | `UInt8`; `UInt16` | `Int` |
| `float` | `Float32` | `Float64` |
| `char *` | `String` or `String?` | the same |
| a pointer | `Ptr(Layout)`, `Ptr(Void)`, or a pointer to a scalar or a pointer (`int *` is `Ptr(Int32)`, `uint8_t *` is `Ptr(UInt8)`, `T **` is `Ptr(Ptr(T)?)`); `Ptr(T)?` where C may give NULL | the same |

The five narrow names (`Int8`, `Int16`, `UInt8`, `UInt16`, `Float32`) are written only in a `fun` signature, a C layout's field and a `Ptr`'s type (`Ptr(UInt8)` anywhere). A value from C converts exactly. A value to C keeps its value or traps (`avant runtime: 256 out of range for the C type UInt8 (0..255)`); a `Float64` rounds to the nearest `Float32`.

<!-- check: fragment needs a C library of its own; the tested twin is tests/fixtures/ffi/cscalars.av -->
```avant
lib img {
  fun img_scale(n: UInt32, gain: Float32): UInt8
}
```

### Layouts and Ptr

A `struct` inside a `lib` block is a C layout (C's size, alignment and field offsets), not an Avant value: it is never built with `{ }`; its fields are read and written through a `Ptr(T)`, and its methods take a `Ptr(T)` receiver. A C layout, and an opaque C type (a name a `lib` block writes in `Ptr(Ctx)` without declaring it), is its module's: two packages' `Pair` or `Ctx` are two types, so one's pointer is not the other's. A module that uses the name without writing it in a `lib` block of its own means the one module's that does; when two do, it names the module (`Ptr(net.Ctx)`).

```avant
lib c {
  struct Pair {
    a: Int32
    b: Int32
  }
  fun malloc(size: Int): Ptr(Pair)
  fun free(p: Ptr(Pair))
}

fn (p: Ptr(Pair)) sum: Int32 {
  p.a + p.b
}

fn main {
  p = c.malloc(Pair.size)
  p.a = 40
  p.b = 2
  puts(p.sum())     // => 42
  c.free(p)
}
```

`Ptr(T)` is for a layout `T`, a C scalar or a pointer (the elements of a C array), `Ptr(Void)` for a pointer you only pass around or convert with `.as(T)`; a `Ptr` of an Avant type (`Ptr(String)`, `Ptr(Array(Int))`) is a compile error. Memory from C is C's: the collector neither moves nor frees it. `Pair.size` is the layout's C size (`sizeof(Pair)`), known when compiling, so `c.malloc(Pair.size)` replaces a size counted by hand; it takes the integer type its place wants, as a literal does.

`p[i]` reads element `i` of the C array a `Ptr` points to (`p[0]` its one value): `Ptr(UInt8)`, `Ptr(Int32)`, `Ptr(Ptr(Reply)?)` and the rest; `p[i] = v` writes it. A narrow element reads as its Avant type and is range-checked when written, as a layout's field. C gave no length, so nothing checks `i`: the count comes from C (`elements`, `len`) and stays your code's to respect. A NULL `p` traps.

```avant
lib c {
  fun calloc(n: Int, size: Int): Ptr(Int32)
  fun free(p: Ptr(Int32))
}

fn main {
  xs = c.calloc(3, 4)       // C's int[3]
  for i in 0..3 {
    xs[i] = (i * 10).to_i32()
  }
  xs[2] += 1
  puts(xs[1] + xs[2])       // => 31
  c.free(xs)
}
```

A field `message: Int8[504]` is C's `char message[504]` (C's order, `T[N]`: `T` a C scalar, a `Ptr` or a layout, `N` an integer literal or a module constant written as one): it takes C's room and alignment, so the fields after it sit where C puts them. It is no value: `e.message[i]` reads or writes one element (checked against `N`), `e.message.size` is `N`, and an `Int8` or `UInt8` array's `e.message.to_s()` is its text up to the first NUL (at most `N` bytes).

```avant
lib c {
  struct Err {
    code: Int32
    tag: UInt8[4]
    next: Int32
  }
  fun calloc(n: Int, size: Int): Ptr(Err)
}

fn main {
  e = c.calloc(1, Err.size)
  e.tag[0] = 111
  e.tag[1] = 107
  e.next = 7
  puts("${e.tag.to_s()} ${e.tag.size} ${Err.size}")   // => ok 4 12
}
```

`Ptr(T)?` is the nullable pointer: one word, `nil` is C's NULL, in a `fun` result or parameter, a layout's field, and anywhere in Avant code. Declare it where C may give NULL (a failed `malloc`, the end of a list) and test it as any optional:

```avant
lib c {
  struct Node {
    v: Int32
    next: Ptr(Node)?
  }
  fun calloc(n: Int, size: Int): Ptr(Node)?
}

fn length(head: Ptr(Node)?): Int {
  n = 0
  cur = head
  while node = cur {
    n += 1
    cur = node.next
  }
  n
}

fn main {
  if a = c.calloc(1, Node.size), b = c.calloc(1, Node.size) {
    a.next = b
    puts(length(a))         // => 2
  }
  puts(length(c.calloc(1, 1 << 62)))   // => 0
}
```

`v.as(T)` reads a `Ptr(Void)` as a `Ptr(T)` (C's cast of a `void *`; `T` any type a `Ptr` points to, `v.as(Ptr(Node)?)` for an array of pointers), and any `Ptr` passes as a `Ptr(Void)`, as C converts to `void *`: one `malloc` serves every layout.

```avant
lib c {
  struct Pair {
    a: Int32
    b: Int32
  }
  struct Node {
    v: Int32
    next: Ptr(Node)?
  }
  fun malloc(size: Int): Ptr(Void)?
  fun free(p: Ptr(Void))
}

fn main {
  if v = c.malloc(Pair.size), w = c.malloc(Node.size) {
    p = v.as(Pair)
    n = w.as(Node)
    p.a = 2
    n.v = 40
    puts(p.a + n.v)     // => 42
    c.free(p)
    c.free(n)
  }
}
```

A plain `Ptr(T)` can still hold NULL when C gives one: a field read or written through it traps, naming the layout and the field, after the program's output is flushed (`avant runtime: the field a read or written through a NULL Ptr(Pair) (...) at app.av:7:8`); inside a task or an HTTP handler it fails that task or request alone. A `String?` field reads a NULL as `nil` and stores `nil` as NULL; a plain `String` field that holds NULL (C left it unset, or `release` made it null) traps when read, naming the field (`avant runtime: the C field Holder.name is NULL (declare it String? to read NULL as nil)`).

#### Arrays of structs, C unions, and function-pointer fields

- **Indexing `Ptr(Layout)[i]`** returns a pointer to the `i`-th element (`p[i].a = 10`), using the layout's `size` as stride.
- **`union Name { ... }`** inside a `lib` block declares a C union where all members overlap at offset 0, with size rounded up to the maximum member alignment.
- **Function-pointer fields** in a C `struct` (such as `cb: (fn(Int32): Int32)?`) accept a matching top-level function, a non-capturing lambda, or `nil` (NULL).

```avant
lib c {
  struct Pair {
    a: Int32
    b: Int32
  }
  union Val {
    i: Int32
    l: Int
  }
  fun calloc(n: Int, size: Int): Ptr(Void)
  fun free(p: Ptr(Void))
}

fn main {
  raw = c.calloc(2, Pair.size)
  p = raw.as(Pair)
  p[0].a = 10
  p[1].b = 32
  puts(p[0].a + p[1].b)    // => 42
  c.free(raw)

  u = c.calloc(1, Val.size).as(Val)
  u.l = 0x000000010000002a
  puts(u.i)                // => 42
  c.free(u)
}
```

### Strings in C memory

The collector moves objects, so a heap value handed to C must stay put while C can see it.

- **For a call**, nothing is needed: arguments stay put while the C function runs (a [blocking call](#blocking-calls)'s are pinned for it).
- **For a bounded span longer than a call**, `pin(value) { ... }` keeps it put for the block and unpins it on every way out; pins are counted, so nested pins compose.
- **Stored into a C field** (`h.name = s`), a `String` stays pinned until `release` says C is done with that field; overwriting the field keeps the old value pinned too. A slice that shares its string's bytes is stored as a copy of its own.

<!-- check: fragment needs C functions of its own; the tested twin is tests/fixtures/ffi/release.av -->
```avant
lib cfg {
  struct Holder {
    name: String
    id: Int
  }
  fun holder_new: Ptr(Holder)
  fun holder_keep(h: Ptr(Holder))
  fun holder_forget
  fun holder_free(h: Ptr(Holder))
}

fn main {
  h = cfg.holder_new()
  h.name = "first-${1}"
  cfg.holder_keep(h)          // C keeps the pointer
  h.name = "second-${2}"      // "first-1" stays pinned
  cfg.holder_forget()         // C drops what it kept
  release(h.name)             // both values unpinned; h.name is now null
  cfg.holder_free(h)          // or release(h) before freeing it
}
```

- `release(h.name)` unpins every value Avant stored into that field, current and overwritten, and makes the field null if it still holds one of them.
- `release(h.at)` does the same for every `String` field of a nested layout, `release(h)` for every field of the struct `h` points to: write it before C frees the struct.
- Releasing twice, or a field Avant never stored, does nothing. A value C stored itself is left in place. A pin taken by `pin(x) { }`, or by storing the same value into another field, stays.
- `release` is a statement taking a C-layout field that holds a `String` (directly or in a nested layout) or a `Ptr` to such a layout; anything else is a compile error.
- **Forgetting a release costs memory, never correctness** (the value stays pinned until exit). **Releasing too early is a dangling C pointer**: the next collection may move or free the value under C. Neither the compiler nor `AVANT_GC_VERIFY=1` can see C's reads.

A C buffer with a length (a `char *str` with its `size_t len`, a document's bytes, a message's payload) is copied out with `Bytes.from_c(p, n)`, or `String.from_c(p, n)`: `n` bytes at `p` (any `Ptr`, or a `Ptr(T)?`) into a new value, NUL bytes kept; a `String` result or field stops at its first NUL. For a NUL-terminated C string returned via `Ptr(Void)` or `Ptr(UInt8)`, `String.from_c(p)` copies up to the first NUL byte. When `n == 0`, even a `nil` pointer safely returns `""` or empty `Bytes`; a negative `n`, or a NULL `p` with `n` above 0, traps. In the other direction, `Bytes` may be passed directly as a `lib` `fun` parameter (`const uint8_t *`), preserving embedded NUL bytes and pinned across `blocking` calls. As Go's `C.GoBytes` and `C.GoStringN`, `from_c` is a copy: C may free its buffer afterwards.

```avant
lib c {
  fun calloc(n: Int, size: Int): Ptr(UInt8)
  fun free(p: Ptr(UInt8))
}

fn main {
  p = c.calloc(4, 1)
  p[0] = 104
  p[2] = 105
  b = Bytes.from_c(p, 4)
  c.free(p)
  puts(b.size)     // => 4
  puts(b[2])       // => 105
}
```

### Callbacks

A `fun` parameter of an Avant `fn` type declares a C callback: pass a function name or a lambda that captures nothing, and C calls it with exactly the declared arguments.

```avant
lib c {
  struct Two {
    a: Int32
    b: Int32
  }
  fun malloc(size: Int): Ptr(Two)
  fun free(p: Ptr(Two))
  fun qsort(base: Ptr(Two), count: Int, size: Int, compare: fn(Ptr(Two), Ptr(Two)): Int32)
}

fn ascending(x: Ptr(Two), y: Ptr(Two)): Int32 {
  x.a - y.a
}

fn main {
  two = c.malloc(8)          // to C, two Int32 side by side are an array of two ints
  two.a = 9
  two.b = 4
  c.qsort(two, 2, 4, ascending)
  puts(two.a)    // => 4
  puts(two.b)    // => 9
  c.free(two)
}
```

A capturing lambda, a `fn` value held in a variable, and a C function returning a function pointer do not compile. A callback's type may use the five narrow names (`fn(UInt8, Float32): Int16`): the Avant function takes and returns their Avant types (`fn(Int, Float64): Int`), each argument converts exactly on the way in, and the result is checked on the way out (out of range traps; a `Float64` rounds to the nearest `Float32`), as for a `fun`'s own parameters.

A callback may run on a thread the C library started (an event loop's, a delivery thread), and a binding written for such a library has four things to know:

- The thread needs nothing from the binding: its first callback registers it with the collector, it is native between callbacks (it holds no collection up while it waits in C), and its exit unregisters it.
- An Avant object C keeps for later callbacks (a context passed as `ctx`, `closure` or `privdata`) must stay put as long as C holds it: pin it (`pin(ctx) { ... }`) around the whole span in which C may call back with it, not only the call that hands it over.
- The checker cannot see that C shares the context with another thread: a callback that writes the context's fields directly races the program's own threads, and nothing refuses it. Share through a `sync.Mutex` or a `sync.Channel` the context holds instead: a callback may lock the one and send on the other, so a library's thread can hand each message to a task.
- A C function that waits for such a callback to run (a synchronous call that the library's own thread completes, a disconnect that joins its event loop) is declared [`fun blocking`](#blocking-calls). Without the mark the program hangs: the callback's registration, and any collection it needs, waits for the caller, which waits in C for the callback.

#### Stateful callbacks (`sync.Callback`)

C APIs that accept a `void *userdata` alongside a function pointer (like `qsort_r` or event loops) can invoke a capturing Avant closure or pass a GC-managed object via `sync.Callback(T)` from `std.sync`. `Callback(T).new(value)` pins the value in the GC and returns a handle whose `.ptr()` is a stable `Ptr(Void)`; inside the C trampoline, `sync.Callback(T).from_ptr(ud)` recovers the value; `.close()` unpins it when C is done (and is idempotent).

```avant
import std.sync

lib c {
  fun calloc(n: Int, size: Int): Ptr(Void)
  fun free(p: Ptr(Void))
  fun qsort_r(base: Ptr(Void), n: Int, size: Int, cmp: fn(Ptr(Void), Ptr(Void), Ptr(Void)): Int32, arg: Ptr(Void))
}

fn main {
  desc = true
  cmp = (a: Int32, b: Int32) { if desc { b - a } else { a - b } }
  cb = sync.Callback(fn(Int32, Int32): Int32).new(cmp)

  raw = c.calloc(3, 4)
  arr = raw.as(Int32)
  arr[0] = 1
  arr[1] = 3
  arr[2] = 2

  c.qsort_r(raw, 3, 4, (pa: Ptr(Void), pb: Ptr(Void), ud: Ptr(Void)) {
    f = sync.Callback(fn(Int32, Int32): Int32).from_ptr(ud)
    f(pa.as(Int32)[0], pb.as(Int32)[0])
  }, cb.ptr())

  puts("${arr[0]} ${arr[1]} ${arr[2]}")    // => 3 2 1
  cb.close()
  c.free(raw)
}
```

### Blocking calls

A C function that can wait (for the network, a disk, a lock, a timer or another thread) is declared `fun blocking`, or inside a `blocking { }` group of its `lib`:

```avant
lib c {
  fun blocking usleep(us: UInt32): Int32
  blocking {
    fun sleep(seconds: UInt32): UInt32
  }
}

fn main {
  h = spawn {
    _ = c.usleep(200000)    // 0.2 s in C; the other threads go on meanwhile
    1
  }
  n = 0
  for i in 0..100000 {
    n += "item-${i}".size   // allocates, and collects, while the task waits
  }
  puts(n + (h.join() ?? 0))   // => 988891
}
```

- **While a blocking call runs, its thread is native:** the other threads allocate and collect without waiting for it. An unmarked call that blocks holds every other thread's next collection until it returns, and one that waits for another Avant thread (a C library's thread calling back) never returns.
- **In a task, the call gives its pool run back** while C blocks, so a queued task starts at once, and waits for a run again before the task goes on: two tasks in a driver's round trip no longer keep a pool of 2 from running a third.
- **Its heap arguments stay pinned for the call:** a `String` or `Bytes`, an array, a hash, a `Buf` or a class object, and an array's or a `Buf`'s elements, which C may read in place; the strings of a struct passed by value too. The result, and what C wrote through `&x`, are read after the thread is back.
- **What C may touch meanwhile** is C memory and the call's own arguments: not other Avant objects (what an argument's fields point to may move), and no runtime function except through a callback. A callback C makes during the call, on the caller's thread or its own, runs as any Avant code: the thread rejoins the collector for it and is native again after it.
- **When to mark:** every call that may wait: a driver's request (`valkeyCommandArgv`, `mongoc_cursor_next`, `natsSubscription_NextMsg`, `sqlite3_step` on a busy database), a read of a socket or a pipe, a sleep, a lock, a join. A call that only computes (`strlen`, `crc32`) stays unmarked: an unmarked call compiles to the call alone, and a marked one adds a few runtime calls and its pins.
- `avant bind` never adds the mark: whether a function waits is in its documentation, not in its header.

### Linking C code

```sh
avant compile app.av --lib z            # link a system library: -lz
avant compile app.av --lib build/libvalkey.a   # link a library file (a path, or a name ending .a or .so)
avant compile app.av --cc helper.c      # compile and link a C file (or link a .o)
avant run app.av --lib z
```

A project's own C, and the C a package wraps, can be named once in `avant.toml` instead ([C in a package](#c-in-a-package)).

The C and math libraries need no flag; PCRE2 (for computed `std.regex` patterns) is compiled into the runtime shipped with `avant`, while SQLite (vendored) and OpenSSL (`std.tls`) are linked on demand.

### avant bind

`avant bind HEADER.h` reads a C header with libclang and prints a `lib` block to keep and edit; it builds and writes nothing. Given this header,

```c
int avant_add(int a, int b);
void *avant_sentinel(void);
int avant_is_null(void *p);
```

`avant bind add.h` prints:

<!-- check: compile decls -->
```avant
// generated by avant bind from add.h
lib add {
  fun avant_add(a: Int32, b: Int32): Int32
  fun avant_sentinel: Ptr(Void)
  fun avant_is_null(p: Ptr(Void)): Int32
}
```

- Each C scalar type maps to its exact name ([C types](#c-types)); a type with no Avant name (`long double`) fails the bind with a message.
- A `char *` result is bound as `String?` (C returns NULL for "absent" or "failed"), a `char *` parameter as `String`.
- Any other pointer is bound as `Ptr` of its pointee: `int *` as `Ptr(Int32)`, `unsigned char *` as `Ptr(UInt8)`, a pointer to a pointer as `Ptr(Ptr(T)?)` (`char **` is `Ptr(Ptr(Int8)?)`, `void **` is `Ptr(Ptr(Void)?)`), in a function and in a layout's field.
- A named four-byte C enum becomes an `enum` in the `lib` block, used by the functions and layout fields of that type: the name in CamelCase without a trailing `_t` (`enum http_method` is `HttpMethod`, `color_t` is `Color`), the constants lower-cased with their values (`HTTP_GET = 0` is `http_get = 0`). It is stored as C's `int`, and every value C gives (a result, a field, a callback's argument) is checked: a non-member traps, naming the enum and the number. An alias (a second constant with the same value) is dropped, named in a comment; a value outside `Int32`, a constant that is not a valid Avant member name, or two constants equal after lower-casing leave the enum out with a comment, its functions taking `Int32`.
- An anonymous enum (`enum { FLAG_A = 1, FLAG_B = 2 };`, how C spells constants) becomes [module constants](#constants) after the `lib` block, lower-cased, with C's values (`pub const flag_a = 1`); a name that is no Avant name, or one an earlier constant took after lower-casing, is left out with a comment.
- `--lib NAME` names the block. It needs libclang 20 (`sudo apt install libclang1-20`); a release ships the `avant-bind` helper beside `avant`.

## Macros

`quote` pastes code, `#()` splices a value into it, and one compile-time loop walks a type's fields; there is no general compile-time interpreter.

```avant
struct Point {
  x: Int
  y: Int
}

comptime {
  for f in Point.fields {
    quote {
      fn #(f.name)(p: Point): #(f.type) {
        p.#(f.name)
      }
    }
  }
}

fn main {
  p = Point { x: 3, y: 4 }
  puts(x(p))    // => 3
  puts(y(p))    // => 4
}
```

That pastes two functions, `fn x(p: Point): Int` and `fn y(p: Point): Int`.

### Quote and splice

`quote { ... }` pastes functions at the top level or in a type's body, and statements inside a function. `#(expr)` splices, and only inside a `quote`: a name, a type, or a string that becomes a name.

```avant
quote {
  fn #("tripled")(n: Int): Int {
    n * 3
  }
}

fn main {
  puts(tripled(7))    // => 21
}
```

Names a quote introduces are hygienic: they do not capture names at the paste site. A `quote` inside a `quote` is an error.

### The field walk

`comptime { for f in Type.fields { quote { ... } } }` runs its quote once per field, with `f.name` and `f.type` to splice. In another module than the type's, the walk sees only `pub` fields.

The `for` here is not the `for` statement: it runs while the program compiles, only over a type's `fields`, and its body is one `quote`; a `comptime` block holds exactly that form, and anything else in one (a range, an array, another statement) is a compile error that spells the form out.

Over a generic type, `f.type` is the field's type as declared, naming the type's parameters: the functions the walk writes are generic, and each instance reads its own field types.

```avant
struct Box(T) {
  value: T
  count: Int
}

comptime {
  for f in Box.fields {
    quote {
      fn #(f.name)(b: Box(T)): #(f.type) {
        b.#(f.name)
      }
    }
  }
}

fn main {
  a = Box { value: "text", count: 2 }
  b = Box { value: 1.5, count: 3 }
  puts(value(a))                // => text
  puts(value(b) * 2.0)          // => 3.0
  puts(count(a) + count(b))     // => 5
}
```

## Builtins

The prelude, used without an import, is the types and methods above ([Strings](#strings), [Arrays](#arrays), [Hashes](#hashes), [Sets](#sets), [Bytes and Buf](#bytes-and-buf)) and these free functions; files and directories are [std.fs](#files-and-directories)'s, processes and the environment [std.process](#processes-and-environment)'s:

| Area | Names |
| --- | --- |
| Output and input | `puts`, `print`, `eputs`, `eprint`, `exit`, `read_line` |
| Time | `now_ms`, `now_us` |
| Formatting | `fmt_float` |
| Strings | `str_to_f_slice`, `chr`, `repeat_byte` ([String operations](#string-operations)) |

Runnable programs using them are in [examples/](examples), in the repository and in the release archive beside `avant`. In the tables below, a dash means there is nothing to say: no parameter, no result, or no failure.

### Output

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `puts(x)` | `x`, any printable value; none for `puts()` | — | a failed write stops the program with a message, status 1 | writes `x` and a newline to stdout; `puts()` an empty line |
| `print(x)` | `x` | — | as `puts` | writes `x` alone to stdout |
| `eputs(x)` | `x`, or none | — | as `puts` | writes `x` and a newline to stderr; `eputs()` an empty line |
| `eprint(x)` | `x` | — | as `puts` | writes `x` alone to stderr |
| `exit(status)` | `status`, 0 to 255 | never returns | a status outside 0 to 255 traps at the call (`exit status 256 out of range (0..255)`) | writes nothing: flushes stdout, removes the program's temporary directory and ends the process with that exit status, from any task |

```avant
enum Level { low, high }

fn main {
  print("level: ")
  puts(Level.high)                    // => level: high
  n = "12".to_i() ?? 0
  puts(n * 2)                         // => 24
  eputs("this line goes to stderr")
}
```

`x` is written exactly as `"${x}"` ([Printing](#printing)): a number, a `Bool`, a `String` (every byte, a NUL included), a type with its own `to_s`, an enum, an error, or a union of those; `puts(x)` of an `Int?` is a compile error naming the ways to open it. stdout is buffered, stderr is not; a write to stderr first flushes stdout, so both keep their order (a terminal, `2>&1`). As `exit` never returns, like `return` it may end an [`else e` guard](#reading-the-error-itself), a function with a result, or a value-giving `switch` arm. Without it, the exit status is `main`'s result.

### Input

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `read_line()` | — | `String \| IoError \| Nil`: the next line of standard input without its newline (or a `\r` before it), an unterminated last line included | `nil` at the end; an `IoError` if the read fails | when stdout is a terminal, `read_line` flushes it first, so a `print` prompt shows |
| `fs.read("/dev/stdin")` | — | `String \| IoError` | as [`fs.read`](#files-and-directories) | reads all of standard input |

`while line = read_line() { ... } else e { ... }` walks the lines; the `else` runs once at the end, with `e` the `IoError` or `nil` ([While](#while)).

```avant
fn main {
  count = 0
  while line = read_line() {
    count += line.size
  } else e {
    if err = e {
      eputs("cannot read: ${err}")
      exit(1)
    }
  }
  puts(count)                         // => 0
}
```

With an empty input it prints 0. `read_line() ?? ""` reads one answer, the end as empty.

### Files and directories

`std.fs` (`import std.fs`, then `fs.read(path)`): every `path` is a `String`.

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `fs.read(path)` | `path` | `String \| IoError`: the whole file | an `IoError` | |
| `fs.write(path, body)` | `path`, `body: String` | `Int \| IoError`: the bytes written | an `IoError` | the file is created or replaced |
| `fs.append(path, body)` | `path`, `body: String` | `Int \| IoError`: the bytes written | an `IoError` | `body` goes at the file's end; a missing file is created |
| `fs.open(path)` | `path` | `fs.Reader \| IoError`: the file, to read line by line | an `IoError` | `fs.open` never holds the whole file |
| `r.read_line()` | — | `String \| IoError \| Nil` | as [`read_line`](#input) | a `Reader`'s `r.read_line()` is [`read_line`](#input) on its file |
| `r.close()` | — | — | — | closes the file; it also closes at the end, or on an error; a reader dropped earlier keeps it open until the program ends |
| `r.scoped((f) { ... })` | a lambda taking the reader | — | — | runs the lambda with the reader, then closes the file, however much the lambda read: the way to stop early without keeping the descriptor (the handle is not closed automatically by the collector) |
| `fs.size(path)` | `path` | `Int \| IoError`: its size in bytes | an `IoError` | |
| `fs.mtime_ns(path)` | `path` | `Int \| IoError`: modification time in nanoseconds since the Unix epoch | an `IoError` | |
| `fs.delete(path)` | `path` | `Void \| IoError`: nothing when the file is removed | an `IoError`; a directory is an error | |
| `fs.rename(from, to)` | `from`, `to` | `Void \| IoError`: nothing when it moved | an `IoError` naming `from` | a file at `to` is replaced |
| `fs.exists(path)` | `path` | `Bool`: a file or a directory is there | — | |
| `fs.is_dir(path)` | `path` | `Bool`: a directory is there | — | |
| `fs.is_file(path)`, `fs.try_is_file(path)` | `path` | `Bool` / `Bool \| IoError`: a regular file is there | `IoError` on `try_is_file` | `false` for directories, devices, FIFOs, and sockets |
| `fs.list(path)` | `path` | `Array(String) \| IoError`: the names, sorted, without `.` and `..` | an `IoError` | |
| `fs.walk(path)` | `path` | `Array(String) \| IoError`: every name below it, as a path relative to it | an `IoError` | `fs.walk` lists a directory before what it holds and the names of each directory sorted; a link to a directory is listed and not followed |
| `fs.make_dir(path)` | `path` | `Void \| IoError`: nothing when the directory and its missing parents are made | an `IoError` | one that is there already is fine |

```avant
import std.fs

fn copy(from: String, to: String): Int | IoError {
  text = fs.read(from)?
  fs.write(to, text)?
}

fn main {
  _ = fs.write("notes.txt", "remember the milk\n")
  puts(copy("notes.txt", "copy.txt") ?? -1)       // => 18
  puts(copy("missing.txt", "copy.txt") ?? -1)     // => -1
  puts(fs.exists("copy.txt"))                     // => true
  names = fs.list(".") ?? []
  puts(names.has("copy.txt"))                     // => true
  _ = fs.append("copy.txt", "and eggs\n")
  puts(fs.size("copy.txt") ?? -1)                 // => 27
}
```

```avant
import std.fs

fn longest(path: String): Int | IoError {
  r = fs.open(path)?
  best = 0
  while line = r.read_line() {
    if line.size > best {
      best = line.size
    }
  } else e {
    if err = e {
      return err
    }
  }
  best
}

fn main {
  _ = fs.write("poem.txt", "one\nthree\n")
  puts(longest("poem.txt") ?? -1)                 // => 5
  puts(longest("missing.txt") ?? -1)              // => -1
}
```

A directory walk and housekeeping:

```avant
import std.fs

fn remove(path: String) {
  fs.delete(path) else e {
    puts(e.message)
    return
  }
  puts("removed ${path}")
}

fn main {
  fs.make_dir("logs/old") ?? return
  _ = fs.write("logs/old/a.txt", "one\n")
  names = fs.walk("logs") ?? []
  puts(names.size)                                // => 2
  puts(names[1])                                  // => old/a.txt
  puts(fs.is_dir("logs/old"))                     // => true
  puts(fs.size("logs/old/a.txt") ?? -1)           // => 4
  remove("logs")                                  // => cannot delete logs: Is a directory
  fs.rename("logs/old/a.txt", "logs/b.txt") ?? return
  remove("logs/b.txt")                            // => removed logs/b.txt
  puts(fs.exists("logs/old/a.txt"))               // => false
}
```

An `IoError` has `op` (`"read"`, `"write"`, `"list"`, `"open"`, `"stat"`, `"delete"`, `"rename"` or `"make"`), `path` and `errno` (the OS error number); its message reads `cannot read notes.txt: No such file or directory`. `IoError` and `ProcessError` are the prelude's, since [`read_line`](#input) gives an `IoError` too: they are named bare, and a program that uses neither `read_line`, `std.fs` nor `std.process` may declare its own. The module's functions are named only with its name (`fs.read`, never a bare `read`), so a program's own `read` beside the import is its own.

### Processes and environment

`std.process` (`import std.process`): a `program` is a `String` and `args` an `Array(String)`; a program name without `/` is looked up on `PATH`.

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `process.args()` | — | `Array(String)`: the program's name, then its arguments ([Program arguments](#program-arguments)) | — | |
| `process.env(name)` | `name: String` | `String?` | `nil` when the variable is not set | |
| `process.env_set(name, value)` | `name`, `value: String` | — | a name that is empty or holds `=` traps | sets it for this program and the programs it runs after; the environment is the process's, so set it before starting tasks that read it |
| `process.run(program, args)` | `program`, `args` | `Int \| ProcessError`: its exit status | a `ProcessError` (below) | runs the program and waits; the child shares the program's stdin, stdout and stderr |
| `process.output(program, args, input)` | `program`, `args`, `input: String` (`""` when left out) | `process.Output \| ProcessError`: its `status`, `stdout` and `stderr` | a `ProcessError` | runs the program with `input` on its stdin, then end of input, waits, and reads its stdout and stderr as they come, so it never stalls (a child that stops reading early is not an error) |
| `process.output_into(program, args, out, err, input)` | `program`, `args`, `out: Buf`, `err: Buf`, `input` (`""` when left out) | `Int \| ProcessError`: its exit status | a `ProcessError` | `process.output` into the caller's buffers: the child's stdout is appended to `out` and its stderr to `err`, so a loop that runs many programs reuses two `Buf`s instead of making two strings each time |
| `process.start(program, args)` | `program`, `args` | `process.Child \| ProcessError` | a `ProcessError` | starts the child with stdout piped for streaming line-by-line reads (`child.read_line()`, `child.wait()`, `child.scoped((c) { ... })`) |

```avant
import std.process

fn main {
  status = process.run("sh", ["-c", "exit 3"]) ?? -1
  puts(status)                                           // => 3
  puts(process.run("no-such-program", ["x"]) ?? -1)      // => -1
  if home = process.env("HOME") {
    puts(home.size > 0)                                  // => true
  }
  puts(process.args().size)                              // => 1
  process.env_set("GREETING", "shout")
  if r = process.output("sh", ["-c", "echo $GREETING | tr a-z A-Z"]) {
    puts(r.stdout.strip())                               // => SHOUT
    puts(r.status)                                       // => 0
  }
}
```

**A non-zero exit status is not an error**, only the `Int`. A `ProcessError` is a program that could not start (`errno`) or a signal killed (`signal`): `cannot run ls: No such file or directory`, `sh killed by signal 9 (Killed)`. To keep a child's output in a file, write `process.output`'s `stdout` with `fs.write`, or let a shell redirect it (`process.run("sh", ["-c", "make > build.log 2>&1"])`). `process.signal_of(e.signal)` names the signal (`Signal.kill`).

**Signals.** A program that a SIGTERM or a SIGINT ends (`kill`, Ctrl-C) first writes what it printed and standard output still buffers, as a crash does, then dies by the signal (status 143, 130). `process.Signal` names a signal by its Linux name without `SIG` (`Signal.term`, `Signal.int`, `Signal.hup`, `Signal.pipe`, `Signal.usr1`, …; `s.number()` is its number, `process.signal_of(n)` the `Signal?` of a number). `process.notify(signals)` delivers the signals it names to the program instead of their default action (ending it), from that call on: its `recv()` waits for the next, in a task, so a server stopped by a container's SIGTERM closes and drains:

<!-- check: compile -->
```avant
import std.http
import std.process

fn main {
  if server = http.listen(8080) {
    server.get("/", (req) {
      http.Response.text("up")
    })
    sigs = process.notify([process.Signal.term, process.Signal.int])
    closer = server.closer()
    _ = spawn {
      _ = sigs.recv()
      closer.close()                 // the connections finish, then serve returns
    }
    server.serve()
    puts("drained")
  }
}
```

A `Signals` value crosses to any task, and its `recv()` waits natively, without counting as running in the pool; each `notify` call has its own pipe of signals, kept in order (at most 16 calls). SIGKILL and SIGSTOP cannot be caught and the crash signals (`segv`, `bus`, `fpe`, `ill`, `abrt`, `trap`) are the runtime's: naming one traps.

### Time and math

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `now_ms()`, `now_us()` | — | `Int` milliseconds, microseconds | — | a monotonic clock, without wrapping: intervals, not the time of day |
| `fmt_float(x, digits)` | | | | in [Floats](#floats); the square root and the exponential are `x.sqrt()` and `x.exp()` |

```avant
fn main {
  t0 = now_us()
  puts(now_us() >= t0)       // => true
  puts(144.0.sqrt())         // => 12.0
}
```

An integer's unsigned text is its bits as an unsigned type, printed: `puts(n.wrap_u32())`, `"${n.wrap_u64()}"`. CRC-32 and SHA-256 are [std.digest](#stddigest)'s; a multiply's high half, carries and rotations [std.bits](#stdbits)'.

The time of day, RFC 3339 text and `time.sleep_ms` are [std.time](#stdtime)'s.

## Standard library

Each module is imported on its own and links only its own C library: a program that never imports `std.regex` does not carry PCRE2.

| Module | Gives you | Stands on |
| --- | --- | --- |
| [`std.json`](#stdjson) | `json.Json.parse`, a document to walk, `JsonBuilder` | pure Avant |
| [`std.regex`](#stdregex) | `regex.Regex.compile`, `Match` values, replace and split | PCRE2, and built-in DFA/PikeVM scanners for literal patterns |
| [`std.http`](#stdhttp) | HTTP server and client (`http.listen`, `http.listen_unix`, `http.get`, `http.serve_workers`), WebSocket server | built-in epoll transport and HTTP/1 parser |
| [`std.ws`](#websocket-client) | the WebSocket client, `ws.connect(url)` | `std.http` |
| [`std.tls`](#stdtls) | TLS client and server (`tls.connect`, `tls.listen`), TCP + STARTTLS, HTTPS, and WSS | system OpenSSL (`-lssl -lcrypto`), linked on demand |
| [`std.sqlite`](#stdsqlite) | embedded SQLite database (`sqlite.open`, prepared statements, transactions) | vendored SQLite 3.54.1 amalgamation, linked on demand |
| [`std.msgpack`](#stdmsgpack) | pure-Avant MessagePack streaming `Packer`/`Unpacker` and bounded DOM `parse` | pure Avant (zero C dependencies) |
| [`std.zlib`](#stdzlib) | `Bytes.compress`, `Bytes.uncompress` | zlib |
| [`std.lz4`](#stdlz4) | LZ4 frame and raw block `compress`/`decompress` | pure Avant (LZ4 frame spec v1.6.4 + XXH32) |
| [`std.base64`](#stdbase64) | `Bytes.to_base64`, `Bytes.from_base64`, and the URL-safe `to_base64_url`, `from_base64_url` | pure-Avant AVX2/SSSE3 Base64 codec |
| `std.hex` | `hex.encode(b)`, `hex.encode_upper(b)`, `hex.decode(s)` (`Bytes \| HexError`) | pure Avant hexadecimal codec |
| `std.float_fmt` | `float_fmt.format(v)`, `float_fmt.format_into(dst, v)` | pure Avant shortest-roundtrip `Float64` formatter (Zmij algorithm) |
| `std.io` | `io.flush_stdout()`, `io.flush_stderr()`, `io.read_password(prompt = "")` | standard stream flushing and TTY no-echo password reading (plain line on piped stdin) |
| `std.ffi` | `ffi.with_c_argv(args, (argv) { ... })`, `ffi.CArgv` (`count`, `ptrs`, `lens`), `ffi.with_buf_bytes(buf, (ptr, len) { ... })`, `ffi.Handle` (`create`, `with_ptr`, `is_closed`, `close`, `begin_close`, `finish_close`), `ffi.c_str_len`, `ffi.c_str_eq`, `ffi.c_str_eq_n`, `ffi.c_str_starts_with` | GC-safe scoped C argv projection, zero-copy pinned `Buf` byte-pointer passing, thread-safe refcounted opaque C handles for `const class` wrappers, and zero-allocation C string views |
| [`std.net`](#stdnet) | `TcpConn`, `TcpListener`, `UnixConn`, `UnixListener`, `hostname` | blocking TCP and Unix sockets, zero OpenSSL |
| [`std.path`](#stdpath) | `join`, `join_all`, `dirname`, `basename`, `ext`, `clean`, `is_abs` | pure Avant POSIX path helpers |
| [`std.log`](#stdlog) | `Level`, `Logger` | structured text and JSON-lines logging with UTC timestamps |
| [`std.digest`](#stddigest) | `crc32`, `crc32_range`, `sha1`, `sha256`, `xxh3_64`, `xxh3_128`, `blake3`, `blake3_keyed`, `blake3_derive_key` | SIMD CRC-32 (PCLMULQDQ), SHA-1/SHA-256 (SHA-NI), XXH3, and BLAKE3 |
| [`std.crypto`](#stdcrypto) | `hmac_sha256`, `hmac_sha1`, `pbkdf2_hmac_sha256`, `aes_256_cbc_*`, `aes_256_gcm_*`, `ecdsa_p256_verify_spki`, `bcrypt_*`, `constant_time_eq` | OpenSSL 3 EVP (AES-NI/PCLMULQDQ/P-256) + SHA-NI HMAC + `crypt_blowfish` bcrypt |
| [`std.bits`](#stdbits) | `bits.mul`, `bits.add`, `bits.sub`, `bits.div` on 128 bits in two words, `bits.rotate_left`, `bits.reverse`, `bits.reverse_bytes`, `bits.len` | the CPU's instructions, through LLVM's |
| [`std.time`](#stdtime) | `time.now()`, `time.Duration`, `time.seconds(n)`, `t.iso()`, `time.Time.parse_iso(s)`, `time.sleep(d)` | the system clock and durations |
| [`std.random`](#stdrandom) | `random.Random.new(seed)`, the generator `shuffle` takes; `random.bytes(n)`, the system's entropy | the kernel's `getrandom` |
| [`std.fs`](#files-and-directories) | `fs.read`, `fs.write`, `fs.open`, `fs.walk` and the rest of the file system | the C library |
| [`std.process`](#processes-and-environment) | `process.args()`, `process.env(name)`, `process.run`, `process.output` | the C library |
| `std.sync` | `Channel`, `Mutex`, `AtomicInt`, `AtomicBool`, `Semaphore`, `WaitGroup`, `Callback`, `Task(T)`, `pool_size`, `set_pool_size` | the runtime's tasks ([Concurrency](#concurrency)); `Channel.send` / `try_send` also support ownership-transferring moves of freshly constructed or consumed local class instances |
| `std.gc` | `gc.hold { }`, `gc.collect()`, `gc.finalize(obj, fn)`, `gc.unfinalize(obj)` | the collector ([Collection hints](#collection-hints)) |
| `std.testing` | `Test`, the checks of a test file | — ([Testing](#testing)) |

The libraries are compiled into the runtime, nothing to install; their speed is theirs ([Reading these numbers](BENCHMARKS.md#reading-these-numbers)). A module's file is its import name: `std.regex` is `lib/std/regex.av`. A failure is an error value (`json.Json.parse` returns `Json | JsonError`); a call that allocates its result usually has an `_into(buf)` twin writing into your `Buf`.

### std.json

```avant
import std.json

fn main {
  text = "{\"name\": \"ada\", \"langs\": [\"avant\", \"c\"], \"age\": 36}"
  if doc = json.Json.parse(text) {
    puts(doc.str("name") ?? "?")       // => ada
    puts(doc.int("age") ?? 0)          // => 36
    if langs = doc.get("langs"), first = langs.at(0) {
      puts(langs.len())                  // => 2
      puts(first.str() ?? "?")           // => avant
    }
    names: Array(String) = []
    if ms = doc.members() {
      for m in ms {
        names.push(m.name)
      }
    }
    puts(names.join(","))                // => name,langs,age
  }

  out = json.Json.object()
  out.set("ok", true)
  out.set("count", 2)
  out.key("tags").arr().add("x").add("y").end()
  out.end()
  puts(out.to_s())                       // => {"ok":true,"count":2,"tags":["x","y"]}
}
```

**Typed decode and encode.** `json.decode(text, T)` reads a value of the type `T` from its fields, `json.encode(value)` writes one: the compiler writes the reading and writing code of each type a program decodes or encodes, from its fields, with nothing describing a type at run time.

```avant
import std.json

enum Role {
  admin
  member
}

struct User {
  pub name: String
  pub age: Int
  pub role: Role
  pub email: String?
  pub tags: Array(String) = []
}

fn main {
  u = json.decode("{\"name\": \"ada\", \"age\": 36, \"role\": \"admin\"}", User) else e {
    puts(e.message)
    return
  }
  puts(u.name)                  // => ada
  puts(u.email ?? "none")       // => none
  puts(json.encode(u))          // => {"name":"ada","age":36,"role":"admin","email":null,"tags":[]}
  if old = json.decode("{\"name\": \"bo\", \"age\": \"old\", \"role\": \"member\"}", User) {
    puts(old.age)
  } else e {
    puts(e.message)             // => at $.age: expected an integer, found a string
  }
}
```

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `json.decode(text, T, ignore_unknown = false, max_depth = 256, max_bytes: Int? = nil, max_entries: Int? = nil)` | `text: String`; `T` a type, written as the argument (`User`, `Array(User)`, `Hash(String, User)`, `Box(Int)`, `geo.Point`); the limits as `Json.parse`'s | `T \| JsonError` | text that does not parse or passes a limit: the parse's `JsonError`; a member of the wrong kind, a missing member (a field neither optional nor defaulted), a member no field names, an enum's unknown name: a `JsonError` whose message names the path (`at $.items[2].name: missing member`) | `ignore_unknown: true` skips the members no field names, at every level |
| `json.encode(value)` | `value` of a type below | `String`: compact JSON | a NaN or an infinity traps, naming it | every pub field, `nil` as `null`, a `Hash` in its order |
| `json.encode_into(buf, value)` | `buf: Buf`, `value` | — | as `encode` | appends the text to `buf` |

| Avant | JSON |
| --- | --- |
| `Int` | an integer (no fraction, no exponent) within `Int` |
| `Float64` | any number |
| `String`, `Bool` | a string; `true` or `false` |
| an enum | a string: its member's name |
| `T?` | `null` for `nil`; in an object, a member left out is `nil` too |
| `Array(T)` | an array |
| `Hash(String, V)` | an object, its members in the document's order (a name given twice: its first value) |
| a struct or a class | an object with a member per field, named as the field; a field with a default may be left out |
| a union or recursive alias whose members have distinct JSON kinds (e.g. `Nil \| Bool \| Int \| Float64 \| String \| Array(T) \| Hash(String, T)`) | dispatched by the JSON value's kind (`null`, boolean, integer/number, string, array, object) |
| `json.Json`, `json.JsonValue` | any value: as it is in the document, or copied out of it ([Reading](#stdjson), below) |

- Any other type (`Int32`, an ambiguous union with two members of the same JSON kind, a `fn`, a `Set`, `Bytes`, a `Hash` with other keys) is a compile error naming the field that holds it (`json.decode cannot read Bad.n: Int32 is not a JSON value std.json reads or writes`); `json.encode` also writes `nil` and a `JsonBuilder`'s text.
- The code sees a type's fields as a [field walk](#the-field-walk) from `std.json` does: its `pub` fields, a generic type's instance with its own field types. A decode builds the value from its fields, so a type with a field that is not `pub` is refused, as a literal outside its module is; a class is built without `initialize`, as a [clone](#clone) is. An encode writes the `pub` fields.
- A type given as an argument is `json.decode`'s alone: `Array(Int)` anywhere else is refused as before (`Array(T) only supports .new`).
- A class that holds itself is read and written one call deeper per level, as a recursive function would; a cycle of objects never ends.

**Which to use.** `json.decode` when the document has a shape a type states (a request's body, a configuration): one call, every member checked, an error that names where. `Json.parse` and the calls below when the shape is loose, or when a few members are read from a large document: nothing is copied out but what is read. `to_value` for a tree that must outlive its document or change. `json.encode` writes a value of the program's types; a `JsonBuilder` writes a document piece by piece, in a shape no type has. A decode reads a type's fields in their declared order, each first from the member after the one the last field took, and searches the object only when that member has another name, so a document whose members come in the type's order (one `json.encode` wrote, or most writers of that shape) costs one name comparison per field; any order reads the same values and errors. Measured (instructions, release), a decode costs less than reading the same members by hand and building the same values: a request-like object of seven members 7% fewer than `doc.str(...)`, `doc.int(...)` and the rest, a document of 10,000 three-number objects 8% fewer than building that `Array` by hand and 3% fewer than summing its numbers in place without building anything. `json.encode` writes into one `Buf`, each field's name (with its comma) one constant copy, a `String` scanned once and its unescaped runs copied whole, numbers formed in place; `json.encode_into(buf, value)` appends to a `Buf` the program reuses (a response's), with no `String` made.

**Reading.** A `Json` is a position in the parsed document, which owns its values and text: nothing to close.

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `json.Json.parse(text, max_depth = 256, max_bytes: Int? = nil, max_entries: Int? = nil)` | `text: String`; the limits (below) | `Json \| JsonError` | a `JsonError` says what the parser found and where: `invalid JSON at byte 7: trailing comma is not allowed`, with the byte offset in `e.offset`, an `Int?` (`nil` when there is none); a limit passed is a `JsonError` naming it; a limit below 1 traps | |
| `get(key)`, `at(index)`, `first` | `key: String`, `index: Int` | `Json?`: a member by name; an array's element or an object's member value by position | `nil` when there is none, and on a value that is neither an array nor an object | on an object `at(i)` is member `i`'s value in the document's order, a repeated name too, and `key_at(i)` its name |
| `len` | — | `Int`: the number of members or elements | — | |
| `key_at(index)` | `index: Int` | `String?`: a member's key | `nil` when there is none | it walks from the first member: to read every member, `members` |
| `arr`, then `next` on it | — | `JsonIter?`: the elements of an array, each in turn (`Json?`) | `nil` for any value but an array, so a walk over a string, a number, an object or `null` is not an empty walk; `next` is `nil` after the last | `if it = v.arr() { for e in it { ... } }` |
| `arr(key)`, then `next` on it | `key: String` | `JsonIter?`: the elements of the member `key` | `nil` when there is no such member or it is not an array | `it = doc.arr("numbers") ?? return bad_request()` |
| `members`, then `next` on it | — | `JsonMembers?`: the members of an object in the document's order, each a `JsonMember` with `name` (`String`) and `value` (`Json`) | `nil` for any value but an object; `next` is `nil` after the last | `if ms = doc.members() { for m in ms { puts("${m.name}: ${m.value.text()}") } }`; one step per member, so a walk over an object of n members reads n, where a loop over `key_at(i)` and `at(i)` reads n²/2 (each starts from the first member); a name given twice is given twice (`get` reads its first) |
| `members(key)`, then `next` on it | `key: String` | `JsonMembers?`: the members of the member `key` | `nil` when there is no such member or it is not an object | |
| `int`, `f64`, `str`, `bool` | — | this value as that type | `nil` when it is another type | `int` is `nil` for anything but a JSON integer (no fraction, no exponent) within `Int`: `3.7`, `3.0`, an integer beyond `Int`, a non-number. `f64` reads any number |
| `int(key)`, `f64(key)`, `str(key)`, `bool(key)` | `key: String` | the same, for a member | the same | |
| `is_null`, `is_bool`, `is_int`, `is_float`, `is_str`, `is_arr`, `is_obj` | — | `Bool` | — | |
| `text` | — | `String`: the value written back as JSON text | — | |
| `to_value` | — | a plain `JsonValue` tree (an Avant class) | — | it outlives the document, and a `JsonBuilder` writes it back (`b.value(v)`); an object's members are in `members`, a `Hash` by name in the document's order (a repeated name keeps its first value) |

**Limits.** A parse (`Json.parse`, `json.decode`) takes three, each a named argument; a document past one is a `JsonError` naming it, never a trap, so a server can parse a client's body with a bound it states:

| Limit | Default | Refuses |
| --- | --- | --- |
| `max_depth` | `256` | arrays and objects nested deeper (the root's depth is 1): `JSON nested deeper than max_depth 256 at byte 4100`, `e.offset` the bracket's; checked by the reader as it goes, an increment and a compare per array or object, so a document a million brackets deep is refused before recursive walks can exhaust the stack |
| `max_bytes` | none | a longer text, before anything is allocated: `JSON text of 70000 bytes is over max_bytes 65536` |
| `max_entries` | none | a document of more values, each array, object, member's name and scalar counted once: `JSON document of 1200 values is over max_entries 1000` |

**Writing.** Each call on a `JsonBuilder` but `to_s` returns the builder, so calls chain.

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `json.Json.object`, `json.Json.array` | — | a `JsonBuilder` | — | start a `JsonBuilder` with an object, an array open (not `obj` and `arr`: those read a parsed value) |
| `json.JsonBuilder.new(cap: 0, dst: nil)` | optional `cap: Int`, `dst: Buf?` | a `JsonBuilder` | — | starts an empty builder with an optional initial capacity or caller `Buf` |
| `json.JsonBuilder.into(buf)` | `buf: Buf` | a `JsonBuilder` | — | starts one that writes into your `Buf` |
| `set(name, v)` | `name: String`, `v` (below) | the builder | — | a member of the open object; `set(name, nil)` writes `null` |
| `add(v)` | `v` (below) | the builder | — | an element of the open array; `add(nil)` writes `null` |
| `key(name)`, then `obj`, `arr` or `value(v)` | `name: String`, `v` (below) | the builder | `key` outside an object traps | a member that is itself a container or a value |
| `end` | — | the builder | `end` with nothing open traps (`avant runtime: json.JsonBuilder.end: nothing open at main.av:4:5`, the program's call) | closes the innermost open object or array |
| `to_s` | — | `String`: the text | `to_s` with containers open traps (`json.JsonBuilder.to_s: 2 containers still open`) | |
| `json.write_escaped(buf, s)` | `buf: Buf`, `s: String` | — | — | writes `s` as a JSON-escaped, quoted string directly into `buf` |
| `json.write_value(buf, v)`, `json.encode_value(v)` | `buf: Buf`, `v: JsonValue` | — / `String` | — | writes a `JsonValue` tree directly into `buf` or returns it as compact JSON text |

`v` is any value `json.encode` writes, written as it writes it ([Typed decode and encode](#stdjson), above): an `Int`, `Float64`, `String` or `Bool`, `nil`, an optional, an `Array`, a `Hash(String, V)`, an enum, a struct or a class by its pub fields, a `Json`, a `JsonValue` (its object's members in their order) or another `JsonBuilder`. Floats use the language's float text (`1.5e-7`, `2.0`); NaN and the infinities have none in JSON, so writing one traps, naming it (`avant runtime: json.encode: nan is not a JSON number; write null or a string for it`). A builder used against its shape traps, saying how (the Errors column).

### std.regex

```avant
import std.regex

fn main {
  if re = regex.Regex.compile(r"(\w+)@(\w+)\.com") {
    if m = re.find("write to ada@example.com today") {
      puts(m.start)                            // => 9
      puts(m.group(1) ?? "")                   // => ada
      puts(m.group(2) ?? "")                   // => example
    }
    puts(re.count("a@b.com, c@d.com"))         // => 2
    puts(re.replace("a@b.com", "$2 at $1"))    // => b at a
    re.close()
  }
}
```

Compiling it prints `dfa: pattern stays on PCRE2 (...)` on stderr (**Two engines**, below).

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `regex.Regex.compile(pattern, caseless = false, match_limit = 10000000, depth_limit = 10000000, heap_limit = 268435456)` | `pattern: String`, `caseless: Bool`, the limits `Int` (below) | `Regex \| RegexError` | a pattern that does not compile is a `RegexError` with PCRE2's reason and the offset it points at (`invalid regular expression at offset 9: missing closing parenthesis`, `e.offset`, an `Int?`, `nil` for a failed match; `e.kind` is `regex.RegexErrorKind.pattern`); a limit below 1 traps | every copy of a `Regex` shares one compiled pattern; a bounded cache makes compiling a pattern again cheap |
| `re.find(text, from = 0)` | `text: String`, `from: Int` | `Match?`: the first match at or after byte `from` | `nil` when there is none; a limit reached traps | |
| `re.try_find(text, from = 0)` | `text: String`, `from: Int` | `Match? \| RegexError`: `find`'s answer, or why there is none | a limit reached is a `RegexError` (`regex.Regex.try_find: match limit exceeded (PCRE2 error -47)`; `e.kind`: `match_limit`, `depth_limit`, `heap_limit`, `memory` or `failed`) | for a pattern or a text from outside |
| `m.start`, `m.end` | — | `Int`: the match's bounds, in bytes | — | a `Match` is a value: there are no global match cursors |
| `m.group(i)`, `m.group("name")` | `i: Int`, or a group's name | `String?`: a group's text | `nil` when it did not take part | |
| `m.span(i)`, `m.group_count()` | `i: Int` | a group's bounds (`Span?` with `lo` and `hi`); the number of groups | — | |
| `re.count(text)` | `text: String` | `Int`: the number of non-overlapping matches | a limit reached traps | |
| `re.matches(text)`, then `next` on it | `text: String` | each match in turn (`Match?`) | `nil` after the last; a limit reached traps | `for m in re.matches(text) { ... }` |
| `re.replace(text, repl)` | `text`, `repl: String` | a new string with every match replaced | a limit reached traps | `re.replace_into(buf, text, repl)` appends it to a `Buf`. In a replacement, `$1` to `$9`, `${1}` and `${name}` insert a group (nothing when it did not take part) and `$$` is a dollar sign |
| `re.split(text)` | `text: String` | `Array(String)`: the pieces between matches, empty pieces kept | a limit reached traps | |
| `re.try_count(text)`, `re.try_replace(text, repl)`, `re.try_replace_into(buf, text, repl)`, `re.try_split(text)`, `re.try_matches(text)` | as their plain twins | `Int \| RegexError`, `String \| RegexError`, `RegexError?`, `Array(String) \| RegexError`; `try_matches`'s `next` is `Match? \| RegexError` | a limit reached is a `RegexError`, as from `try_find` (`regex.Regex.try_split: match limit exceeded (PCRE2 error -47)`) | `try_replace_into` leaves its `Buf` as it was on an error; a walk ends after its error: `while m = it.next() { ... } else e { ... }` |
| `re.close()`, `re.is_closed()`, `re.scoped (r) { ... }` | a lambda for `scoped` | `is_closed` a `Bool` | — | release the pattern; ask; run a block and close on exit. `re.close()` through any copy closes all |

**After close.** Any operation on a closed `Regex` traps (`avant runtime: regex.Regex used after close`), never "no match", as do a `Match`'s named groups and groups past the third (read from the pattern). A `Regex` that is dropped without `close` keeps its compiled pattern until the program ends (it does not register an automatic finalizer), but not its place in the cache: compiling new patterns stays cached.

**Limits.** Each `Regex` has its own, set at `compile` (`regex.Regex.compile(p, match_limit: 100000, heap_limit: 1 << 20)`): `match_limit` bounds the backtracking steps of one match (the default, ten million, is reached in about 40 ms by `(a+)+$` on the JIT), `depth_limit` the interpreter's backtracking depth, and `heap_limit` the bytes one deep match may take (256 MiB by default: the JIT's larger stack and the interpreter's frames). Deep nesting alone (a group repeated many thousands of times) is not a failure: a larger stack, then PCRE2's interpreter, answers it within `heap_limit`. A limit past what PCRE2 holds (32 bits; `heap_limit` in KiB) is the largest it holds. A literal pattern on the built-in DFA scanner never backtracks; its `count` runs on the runtime literal prefilter or PCRE2 and keeps the limits. A pattern may have any number of groups PCRE2 accepts.

**At a limit a match is never "no match"**: `find`, `count`, `replace`, `split` and `matches` trap with the operation and PCRE2's reason (`avant runtime: regex.Regex.replace: match limit exceeded (PCRE2 error -47)`), and their `try_` twins (`try_find`, `try_count`, `try_replace`, `try_replace_into`, `try_split`, `try_matches`) return a `RegexError`. Server code, and any code that matches a pattern or a text from outside, sets the limits and uses the `try_` forms: one request must not end the program.

**Two engines.** The compiler's built-in DFA/PikeVM scanner generator compiles a string-literal pattern with at most one capture group and no named groups directly to native C (no external binary required). Any other pattern runs on PCRE2's JIT, except a pattern whose compiled form is larger than 4 KiB or that holds a lookaround assertion under a repeat (`(?=a)+`, `(?:(?!x).)*`): PCRE2's interpreter matches those, with the same answers and limits, because the JIT's compile time grows faster than such patterns (a 22-byte one took 2.7 s), so a pattern from outside the program cannot hold `compile` for long. A literal one (with a literal `caseless`, if given) that falls back gets a note on stderr, so `avant run`'s stdout stays the program's. PCRE2 backtracks: adversarial patterns and texts can be catastrophic.

### std.http

Cleartext HTTP/1.1 and WebSockets: a server, a blocking HTTP client and a blocking WebSocket client. For TLS, HTTPS, and WSS, use [`std.tls`](#stdtls); `std.http` itself is cleartext only, so `https` and `wss` URLs return an `HttpError`, never a silent downgrade.

```avant
import std.http

fn main {
  if server = http.listen(0) {                 // port 0: the OS picks a free port
    server.get("/hello", (req) {
      server.close()                             // this example answers once, then stops
      http.Response.text("hello ${req.query() ?? "nobody"}")
    })
    port = server.port()
    client = spawn {
      if resp = http.get("http://127.0.0.1:${port}/hello?ada") {
        puts(resp.status)                               // => 200
        puts(resp.body_text() ?? "")         // => hello ada
      }
    }
    server.serve()
    _ = client.join()
  }
}
```

#### HTTP server

`http.listen(port)` binds at once (a bad port fails there); register routes, then `serve` runs until `close`.

<!-- check: compile -->
```avant
import std.http

fn main {
  if server = http.listen(8080, "0.0.0.0") {
    server.get("/", (req) {
      http.Response.text("hello")
    })
    server.post("/echo", (req) {
      http.Response.bytes(req.body()).header("X-Echo", "1")
    })
    server.route("OPTIONS", "/", (req) {
      http.Response.text("", 204)
    })
    server.serve()
  }
}
```

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `http.listen(port, host = "127.0.0.1", max_body = 1048576, loops = 0, max_message = 1048576)` | `port: Int`, `host: String`; `max_body`, `loops` and `max_message` are `Int`s | `Server \| HttpError` | an `HttpError` when it cannot bind | `max_body` bounds a request body; `loops` overrides the event-loop count; `max_message` bounds a WebSocket message |
| `server.port()` | — | `Int`: the bound port | — | |
| `get`, `post`, `put`, `delete`, `patch`, `route(method, path)` | `path: String` (and `method: String`), then the handler, a lambda | the `Server` | one registered from a handler while serving traps (`avant runtime: route GET /x registered while the server is serving: register every route before serve`; the handler's request fails, answered 500) | **routes** are exact paths; no pattern router, middleware or streaming: a framework routes from the fallback. Register every route, WebSocket ones too, the fallback, timers and hooks, before `serve` |
| `fallback((req) { ... })` | the handler, a lambda | the `Server` | as a route | **the fallback**: every request no route names by its method and path goes to it (without one, the server answers 404), so a framework's router gets every request (`/messages/42`); a second call replaces the first |
| `every(ms, () { ... })` | `ms: Int` (1 or more), a lambda | the `Server` | a period under 1 traps (`avant runtime: http.Server.every(0): a period is 1 ms or more`); nothing else: every timer of a server shares the one system timer `http.listen` made, so `every` needs no descriptor and cannot fail | runs every `ms` while serving, the first time `ms` after `serve` starts, on the server's first loop thread; each period is counted from the last deadline, so the timer does not drift, and periods missed while the loop was busy (a slow handler) are skipped, not run in a burst; timers due together run in the order `every` was called; like a handler it must not block, and a trap in it is printed and the server goes on |
| `on_close(() { ... })` | a lambda | the `Server` | as a route | runs once when the server stops, on the thread that called `serve`, after its loops stopped and before `serve` returns (in `close` for a server never served); hooks run in their order |
| a handler, `(req) { ... }` | a `Request` | a `Response` | — | the fields `method` and `path`; `req.query()`, the raw query (`String?`, without the `?`); `req.header(name)`, a header's first value (`String?`, any case); `req.headers()`, all of them; `req.body()`, the body (`Bytes`), and `req.body_text()`, the body as text (`String?`, `nil` when it is not UTF-8); `req.peer()`, the peer's address (`"127.0.0.1"`, `"::1"`; an IPv4-mapped address as IPv4; no port). **A request's headers and peer are read while its handler runs**: they stay in the connection's buffer, and the first read builds the header set (a handler that reads none allocates nothing for them); once the handler has returned, that buffer holds the next requests, so a read then traps (`avant runtime: http.Request.header(name) after the request's handler returned: …`, naming the program's call). A request handed to a task takes them first (`hs = req.headers()`, `who = req.peer()` before the `spawn`); a request from `Request.build` keeps its own |
| `http.Response.text(body, status = 200)`, `http.Response.json(body, status = 200)`, `http.Response.bytes(body, status = 200)`, `http.Response.empty(status = 204)` | `body`: a `String`, `Bytes`; `status: Int` | a `Response` | a `status` outside 200 to 599 traps when written (`avant runtime: a response's status 99 is not 200 to 599: …`): a 1xx is an interim answer, never a handler's (the WebSocket upgrade's 101 is the server's) | `json` sets `Content-Type: application/json`; `empty` builds a body-less response without a `Content-Type` header; the server sets `Content-Length` (omitted on `204` and `304` per RFC 9110), standard REST reason phrases (`201 Created`, `204 No Content`, `401 Unauthorized`, `422 Unprocessable Content`, `429 Too Many Requests`, etc.), and `Connection` |
| `.header(name, value)` | `name`, `value: String` | the `Response` | a header name must be a token (letters, digits, RFC 9110's punctuation) and its value hold no control character but tab, or it traps (`avant runtime: http.Response.header value of X-A holds a control character (byte 13 at 1): …`) | check request text before putting it in a header. A `Content-Type` replaces the one `text`, `json` or `bytes` set (an empty value sends none): a response has one |
| `get(name)`, `has(name)`, `get_all(name)`, `count`, `name_at(i)`, `value_at(i)` | `name: String`, `i: Int` | `String?`, `Bool`, `Array(String)`, `Int`, `String?`, `String?` | — | **headers**, on `req.headers()` and `resp.headers()`: a response's are those received, or for one built in code those it will send (its `Content-Type` first; `Content-Length` and `Connection` are the server's); `for name, value in req.headers() { ... }` walks a `Headers` value in wire order, duplicates included |
| `req.param(name)`, `req.params()`, `http.Params.parse(text)` | `name`, `text: String` | `String?`, a `Params` | — | **query parameters**, decoded as a form is (`+` a space, `%XX` a byte, a `%` without two hex digits kept, bytes that are not UTF-8 read as U+FFFD, one for each maximal subpart of an invalid sequence, as the WHATWG decoder reads them); names exact, order and repeats kept. A `Params` has `get`, `has`, `get_all`, `count`, `name_at`, `value_at` as headers do; `http.Params.parse(req.body_text() ?? "")` reads a form body |
| `http.decode_component(text)` | `text: String` | `String` | — | a path segment percent-decoded (`+` stays `+`), for a router |
| `http.encode_component(text)` | `text: String` | `String` | — | RFC 3986 percent-encoding of a URL component (unreserved bytes `A-Z`, `a-z`, `0-9`, `-`, `_`, `.`, `~` kept; inverse of `decode_component`) |
| `http.Request.build(method, target, headers = [], body = "".bytes, peer = "")` | `method`, `target: String` (a path with an optional `?query`), `headers: Array(Header)`, `body: Bytes`, `peer: String` | a `Request`, as a handler would get it | a header that `.header` would refuse traps | **a request in memory**, for tests that call a handler or a framework's router with it (`peer` sets `req.peer()`) |
| `serve` | — | — | — | runs until `close` |
| `close` | — | — | — | stops the server and lets `serve` return, at the latest at the shutdown deadline (below). An unclosed server keeps its socket until the process exits (no automatic finalizer) |
| `server.closer()` | — | a `ServerCloser` | — | **stopping from a task**: a value that crosses to any task (a number, as a WebSocket sender is), whose `close()` stops the server as `close` does; `spawn { server.close() }` is refused, since a `Server` holds its routes' state. A closer used before `serve` makes `serve` return at once (its `on_close` hooks run); one used after it returned does nothing |

**Bodies** are buffered up to `max_body` (1 MiB by default). Answered, then closed:

| Request | Answer |
| --- | --- |
| a larger body | 413 |
| a chunked request body | 411 |
| a malformed request; more than one `Content-Length` value (two lines, or a list in one, even agreeing); an HTTP/1.1 request without `Host`, two `Host` lines, or a `Host` that is not `host[:port]` (RFC 3986's host, a name or an address, then an optional port) | 400 |

**Limits** are on by default and set like routes, before `serve` (one set while serving traps: `avant runtime: http.Server.head_timeout called while the server is serving: set every limit before serve`); each setter returns the `Server`, 0 turns its limit off, and a negative value traps:

| Limit | Default | When it is passed |
| --- | --- | --- |
| `head_timeout(ms)`: the time a request head may take from its first byte | 10000 ms | 408, closed |
| `min_rate(bytes_per_second, grace_ms = 5000)`: the rate a request body must arrive at, and an answer the client reads must leave at, over each `grace_ms` from when it began to wait; on a WebSocket, a message arriving in parts and what the send queue holds | 240 bytes a second over 5000 ms | a body: 408, closed; an answer or a WebSocket: the connection is closed |
| `body_budget(bytes)`: what the bodies of all requests waiting for theirs may hold together (each its `Content-Length`; a body that arrives with its head holds none) | 268435456 (256 MiB) | 503, closed |
| `memory_ceiling(bytes)`: the process's resident memory, read about once a second | 90% of the container's memory limit (cgroup); off when there is none | new requests: 503, closed |
| `max_connections(n)`: the open connections | 10000, at most the file-descriptor limit less 64 and 8 a loop | the loop's longest idle connection is closed; with none idle, the new one |
| `shutdown_timeout(ms)`: how long `close` waits for what it left to finish (an answer being sent, a WebSocket's closing handshake) | 30000 ms | those connections are closed and `serve` returns |
| `websocket_idle_timeout(ms)`: how long a WebSocket connection may receive nothing before it is pinged, counted as `idle_timeout` (at most 14280000) | 30000 ms | a ping; a pong or anything else starts it again; when it passes again with nothing received, the connection is closed (1006 to its close handler) |
| `idle_timeout(ms)`: how long an HTTP connection may stay idle, no request bytes in and no answer bytes out (at most 14280000) | 30000 ms | the connection is closed, no earlier than `ms` and less than 8 s after it (the event loop counts in 4-second ticks; past 952000 ms in minutes, less than 2 minutes after) |

<!-- check: compile -->
```avant
import std.http

fn main {
  if opened = http.listen(8080) {
    server = opened.head_timeout(5000).min_rate(1000, 2000).max_connections(50000)
    server.get("/", (req) {
      http.Response.text("hello")
    })
    server.serve()
  }
}
```

- **Connections** are kept alive; pipelined requests are answered in order, and the answers to the requests one read brought are written together, in one system call (up to 64 KiB of them; a larger answer goes by itself, in order). One event loop runs per thread of the [pool's count](#the-thread-pool) (`loops` overrides it), all on one port. When the process runs out of file descriptors (or the system of memory for sockets), new connections wait in the kernel's backlog and accepting them is tried again at most once a second, instead of spinning a core.
- **Handlers must not block the loop**: hand slow work to `spawn`, and answer from there through the request's reply (below).
- **What a handler captures is checked as a task's** ([What may cross a task](#what-may-cross-a-task)), since every loop thread runs the same handlers at once (the fallback, `every` and `on_close` too): a number, `Bool`, `String`, `Bytes`, enum, struct of those, `const class`, shareable `fn` closure, `Channel`, `Mutex` or the `Server` itself may be captured, and an `Array` or `Hash` of those; a mutable class or a closure capturing mutable state may not (keep what handlers change in a `Mutex`), the handler cannot assign a captured variable, and a captured `Array` or `Hash` is frozen from the handler's registration on (a change through its name is a compile error, through any other path a trap that fails the request). A handler is a lambda written at the call or a named function; an unverified function value from a variable is refused.
- **An idle HTTP connection is closed** after its `idle_timeout` with no bytes in or out (a request in parts has the limits above too). A WebSocket connection silent for its `websocket_idle_timeout` is pinged, and closed when it stays silent as long again, so a peer gone without a FIN or a reset is noticed.
- **A trap in a handler fails its request, not the server**: it is printed to standard error when it happens (`avant runtime: index 7 out of bounds …`), the handler's stack is dropped without unwinding, and the request is answered 500 (the connection kept or closed as any answer's would be); the next request is served. A trap in a WebSocket handler closes that connection with 1011. What the handler held is given back as for a [task that traps](#when-a-task-traps): a `Mutex` it held in `with` is poisoned, its `pin` blocks and `gc.hold`s end. A trap inside a C callback the handler made, and the runtime's own stops, still end the program.

**Answering later.** A handler whose answer needs slow work (a client request, a query, a child process) takes the request's reply, hands it to a task and returns `http.Response.later()`; the task sends the answer, from any thread. The task gets what it needs of the request from the handler (its headers taken with `req.headers()`, its query, its body), since a request's headers are read only while its handler runs:

<!-- check: compile -->
```avant
import std.http

fn main {
  if server = http.listen(8080) {
    server.get("/report", (req) {
      reply = req.reply()
      _ = spawn {
        switch http.get("http://127.0.0.1:9090/data") {
          case answer: http.Response { _ = reply.send(http.Response.text("report: ${answer.body_text() ?? ""}")) }
          case e: http.HttpError { _ = reply.send(http.Response.text("upstream: ${e}", 502)) }
        }
        0
      }
      http.Response.later()
    })
    server.serve()
  }
}
```

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `req.reply()` | — | an `HttpReply` | called outside the request's own handler while it runs (a request built in memory, one kept past its handler), or for a WebSocket upgrade's request, traps | a number, so it crosses to any task (as `conn.sender()` does); a second call gives the same reply |
| `http.Response.later()` | — | a `Response` | returned by a handler that took no reply, traps (the request is answered 500) | the handler's answer comes through its reply |
| `reply.send(resp)` | a `Response` | `Void \| ReplyError` | `ReplyError.gone` when the request was answered already (a send before, or the server's 503) or its connection closed | written by the connection's loop; a status outside 200 to 599 traps, as in a handler |
| `server.reply_timeout(ms)` | `ms: Int` | the `Server` | as the other limits | how long a request answered later waits for its answer before the server answers it 503 (30000 ms by default) |

Requests pipelined behind one answered later wait for it, so answers keep their order; the connection's idle timeout is off while it waits. A reply kept after its answer, after its connection closed or after `serve` returned answers `ReplyError.gone` and touches nothing else.

#### HTTP client

One blocking request at a time. Redirects are followed (at most five), chunked responses are decoded, and there is no connection pooling. A response's `body` is `Bytes`; `resp.body_text()` reads it as text (`nil` when it is not UTF-8).

<!-- check: compile -->
```avant
import std.http

fn main {
  if resp = http.get("http://127.0.0.1:8080/") {
    puts(resp.status)
    puts(resp.headers().get("Content-Type") ?? "")
    puts(resp.body_text() ?? "")
  }
  if created = http.post("http://127.0.0.1:8080/echo", "payload", headers: ["X-Request-Id": "42"]) {
    puts(created.status)
  }
}
```

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `http.get(url, follow = true, timeout_ms = 10000, idle_ms = 0, headers = [:])` | `url: String`, `follow: Bool`, `timeout_ms: Int`, `idle_ms: Int`, `headers: Hash(String, String)` | `Response \| HttpError` | below | `headers` are sent in the hash's order; name them (`http.get(url, headers: ["Accept": "text/plain"])`) |
| `http.post(url, body, ...)` | `body`, a `String` (sent as `text/plain; charset=utf-8`) or `Bytes` (`application/octet-stream`); then as `get` | `Response \| HttpError` | below | a `Content-Type` in `headers` replaces the body's |
| `http.request(method, url, body, headers, ...)` | `method: String`, `body` a `String` or `Bytes`, `headers` a `Hash(String, String)` or, for a header sent as repeated lines, an `Array(Header)` (`http.Header { name: "Accept", value: "text/plain" }`); then as `get` | `Response \| HttpError` | below | |

| The call returns an `HttpError` when | Message |
| --- | --- |
| its method and header names are not tokens, a header value holds a control character but tab (`http.Response.header`'s rules), or its URL a space or control character: the call sends nothing | naming the part and byte (`invalid request header value of X-A (byte 13 at 1): …`) |
| the response has more than one `Content-Length` value (even identical) or a non-number | `invalid HTTP response body from …` |
| `timeout_ms` passed, whatever had arrived | `request to 127.0.0.1:8080 timed out` |
| with `idle_ms` above 0, no byte arrived or left for that long (the connect included) | `request to 127.0.0.1:8080 stalled: nothing arrived or left for 2000 ms` |

- The client sets `Content-Length` and `Connection`, skipping a caller's. It sends one `Host`: the URL's, or the caller's in its place (to reach a virtual host by address).
- A redirect to another authority (another host or port) is sent the caller's headers without `Authorization`, `Proxy-Authorization`, `Cookie` and `Host`, which were set for the first server; a redirect on the same authority is sent them all.
- A call blocks its thread until the response is complete (from a server handler, `spawn` first): as the framing says (the `Content-Length`, a chunked body's last chunk, or the head alone for HEAD, 204 and 304), or, with neither length nor chunks, when the server closes. Interim answers (`100 Continue`, `103 Early Hints`) are skipped.
- `timeout_ms` is one deadline, kept within a few milliseconds, for the whole call (connection, request, response, every redirect); a slow server does not extend it. Zero or less means the default, 10000. `idle_ms` (0, none, by default) is a second limit, kept to within a quarter of itself: an exchange that sees no byte arrive or leave for that long ends, however much of the deadline is left, so a long download can have a large deadline and still be cut soon when it stalls.

#### Unix domain sockets

`http.listen_unix(path)` binds an HTTP/WebSocket server on a Unix domain socket (removing any stale socket file at `path` first), and `http.get_unix` / `http.request_unix` send HTTP requests over a Unix socket (useful behind a local reverse proxy or for local IPC):

<!-- check: compile -->
```avant
import std.http

fn main {
  if server = http.listen_unix("/tmp/app.sock") {
    server.get("/ping", (req) { http.Response.text("pong") })
    server.serve()
  }
}
```

<!-- check: compile -->
```avant
import std.http

fn main {
  if resp = http.get_unix("/tmp/app.sock", "/ping") {
    puts(resp.body_text() ?? "")
  }
  if resp = http.request_unix("/tmp/app.sock", "POST", "/jobs", body: "payload") {
    puts(resp.status)
  }
}
```

#### Pre-forked workers

`http.serve_workers(workers, fn(id: Int), max_restarts = -1)` forks `workers` independent child processes, passes each child its `0..workers` index, and supervises them from the parent (restarting any worker that exits unexpectedly up to `max_restarts` times, or indefinitely when `-1`, and forwarding `SIGINT`/`SIGTERM` to all children). Each worker can call `http.listen(port)` directly to scale an HTTP server across CPU cores with isolated heaps per process:

<!-- check: compile -->
```avant
import std.http

fn main {
  _ = http.serve_workers(4, (id: Int) {
    if server = http.listen(8080) {
      server.get("/", (req) { http.Response.text("worker ${id}") })
      server.serve()
    }
  })
}
```

#### WebSocket server

WebSocket routes share the HTTP server and its port. A handler runs once per complete message.

<!-- check: compile -->
```avant
import std.http

fn main {
  if server = http.listen(8080) {
    server.websocket("/echo", (conn, msg) {
      _ = conn.send_message(msg)               // echo, text or binary; a full queue drops it
    })
    server.websocket_close("/echo", (conn, code, reason) {
      puts("closed with ${code}")
    })
    server.serve()
  }
}
```

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `websocket(path, (conn, msg) { ... })` | `path: String`, a lambda | the `Server` | a message over `max_message` (1 MiB by default) closes the connection with code 1009 and never reaches the handler | runs once per complete message with an owned `WsMessage` |
| `websocket_view(path, (conn, view) { ... })`, `websocket_view_fallback((conn, view) { ... })` | `path: String`, a lambda | the `Server` | same `max_message` 1009 limit | runs once per complete message with a borrowed `WsView` valid until the current message dispatch finishes on the loop thread (cannot cross `spawn`; guarded by a per-dispatch generation token). `view.is_text`, `view.is_binary()`, and `view.size` are captured at dispatch; `view.byte_at(i)`, `view.body()`, `view.text()`, and `view.to_message()` read or copy the payload (returning `nil`/empty after expiry); `conn.send_view(view)` echoes or forwards directly from the receive buffer with zero GC allocation and zero payload copy (returning `WsSendError.closed` if expired or closed) |
| `websocket_open(path, (conn, req) { ... })`, `websocket_close(path, (conn, code, reason) { ... })` | `path: String`, a lambda | the `Server` | — | run once per connection: `req` is the handshake request (its headers, a cookie or an `Authorization`, its query, its peer), which the handler may check and `conn.close` on; `code` is 1006 when the connection dropped without a close frame |
| `websocket_fallback((conn, msg) { ... })`, `websocket_open_fallback((conn, req) { ... })`, `websocket_close_fallback((conn, code, reason) { ... })` | a lambda | the `Server` | — | fallback WebSocket handlers matching any upgrade path that no exact `websocket(path, ...)` route claims, enabling framework-level routing over WebSockets |
| `conn.id()`, `sender.id()` | — | `Int` | — | stable per-connection identifier for tracking sessions across open, message, and close handlers |
| `msg.text()`, `msg.is_text` | — | `String?`: the text, `nil` for a binary message or bytes that are not valid UTF-8; `Bool` | — | a text message |
| `msg.body`, `msg.is_binary` | — | `Bytes`; `Bool` | — | `msg.body` is always the payload |
| `send_text`, `send_bytes`, `send_message`, `close(code = 1000, reason = "")` | the text, `Bytes` or message; `code: Int`, `reason: String` | `Void \| WsSendError` | `WsSendError.closed` when the connection is closed (or closing), `WsSendError.full` when its send queue is full | a message that cannot go out at once and would leave more than 1 MiB waiting is refused whole (`full`: a slow reader; `_ = conn.send_text(x)` where such a message may be dropped); one the socket has begun to take is always sent whole, or, when no memory is left to hold its rest, the connection is closed. The result cannot be dropped silently ([Errors cannot be dropped](#errors-cannot-be-dropped)) |
| `conn.sender` | — | a sender with the same four calls | — | a connection stays on its loop thread: to answer from a `spawn` block, capture `conn.sender` and send through it |

A `WsConn` kept after its connection closed, or after `serve` returned, answers `WsSendError.closed` to all four. Ping, the close handshake, fragmentation, and RFC 7692 `permessage-deflate` negotiation (`server_no_context_takeover`, `client_no_context_takeover`, `server_max_window_bits`, `client_max_window_bits` 8–15, backed by pure-Avant `std.zlib` when requested by the client) are handled for you, and a silent connection is pinged after the server's `websocket_idle_timeout` and closed if it stays silent (see the limits under [HTTP server](#http-server)). `server.close()` sends code 1001 to open connections.

#### WebSocket client

The client is the module `std.ws`: `ws.connect(url)` opens a connection, a `ws.WsConnection`; its messages are `std.http`'s `WsMessage`.

<!-- check: compile -->
```avant
import std.http
import std.ws

fn main {
  if conn = ws.connect("ws://127.0.0.1:8080/echo") {
    conn.send_text("hi") else e {
      puts("not sent: ${e}")
      return
    }
    switch conn.recv(5000) {
      case msg: http.WsMessage { puts(msg.text() ?? "") }
      case e: ws.WsClosed { puts("closed: ${e.code} ${e.reason}") }
      else { puts("nothing within 5 s") }
    }
    conn.close()
  }
}
```

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `ws.connect(url, timeout_ms = 10000, max_message = 1048576, headers = [])` | `url: String`, `timeout_ms: Int`, `max_message: Int`, `headers: Array(http.Header)` | `WsConnection \| HttpError` | an `HttpError` without connecting for a URL with a space or a control character; "handshake failed" for an answer that is not a valid acceptance (its status 101, `Upgrade`, `Connection` and `Sec-WebSocket-Accept` fields checked) | `timeout_ms` covers the connection and its handshake; `headers` attaches custom handshake headers (such as `Authorization` or `Cookie`). A message from the server longer than `max_message` (the server's limit of the same name) ends the connection with 1009; a frame that breaks the protocol with 1002; a text message that is not UTF-8 with 1007 |
| `recv(timeout_ms = -1)` | `timeout_ms: Int` | `WsMessage? \| WsClosed` | a `WsClosed` once the connection has ended: `code` (the peer's, 1005 when its close frame named none, 1006 without one or after this side's `close`), `reason`, `clean` (whether a close frame came), and `failed` (the close code this side ended the connection with when the server broke a rule: 1002 the protocol, 1007 text not UTF-8, 1009 a message past `max_message`, 1011 out of memory; 0 otherwise) | `nil` only when the timeout passed on an open connection. Blocks: never call `recv` from a server handler |
| `close_code` | — | `Int` | — | 1006 until a close frame arrives |
| `send_text`, `send_bytes`, `send_message` | a `String`, `Bytes`, a `WsMessage` (sent as it came, text or binary) | `Void \| WsSendError` | `WsSendError.closed` after `close`; `full` when no memory is left to queue it | |
| `close` | — | — | — | after `close`, every copy of the connection answers as closed, whatever opens later: a send returns `WsSendError.closed`, `recv` a `WsClosed` (1006), `close_code` 1006, and another `close` does nothing |

Both timeouts use the monotonic clock. An unclosed connection keeps its thread until the process exits. A `spawn` block may capture a `WsConnection`, so one task can wait in `recv` while another sends; a `close` makes the waiting `recv` return a `WsClosed`.

### std.http_parse

A streaming-first, zero-allocation, zero-copy HTTP/1.x request and response parser implemented in pure Avant on top of `std.simd`. Callers pass a `Bytes` buffer and a reusable `Array(HeaderSpan)` with an explicit `max_headers` cap; returned offsets index directly into the caller's `Bytes` with no copying or heap allocation when the header array is pre-reserved. Partial inputs return `ParseStatus.incomplete` so the caller can append more bytes and retry, and malformed inputs return `ParseStatus.invalid`.

```avant
import std.http_parse

fn main {
  raw = "GET /ok HTTP/1.1\r\nHost: example.com\r\n\r\n".bytes
  headers: Array(http_parse.HeaderSpan) = []
  res = http_parse.parse_request(raw, headers, 16)
  puts("${res.consumed} ${res.num_headers}")   // => 39 1
}
```

| Call | Parameters | Result | Note |
| --- | --- | --- | --- |
| `http_parse.parse_request(data, headers, max_headers)` | `Bytes`, reusable `Array(HeaderSpan)`, `Int` | `RequestResult` | clears and fills `headers`; validates RFC 9110 `tchar` methods and header names, trims leading/trailing OWS, rejects `obs-fold` and bare CR |
| `http_parse.parse_response(data, headers, max_headers)` | `Bytes`, reusable `Array(HeaderSpan)`, `Int` | `ResponseResult` | parses HTTP/1.0 or HTTP/1.1 status line, 3-digit `status_code`, optional reason phrase span, and headers |
| `http_parse.parse_headers_at(data, start, headers, max_headers)` | `Bytes`, `Int`, `Array(HeaderSpan)`, `Int` | `Int` | returns new offset `>= 0` past the blank line, `-2` if incomplete, or `-1` if invalid |

### std.tls

`std.tls` provides OpenSSL-backed TLS client and server sockets, plain TCP with in-place STARTTLS upgrade, HTTPS client and server helpers, and WebSocket over TLS (WSS). OpenSSL (`-lssl -lcrypto`) is linked on demand only when a program imports `std.tls`; all socket and handshake operations run in blocking mode so they never stall GC safepoints or sibling tasks. Cross-language measurements are in [BENCHMARKS.md](BENCHMARKS.md#stdtls).

#### TLS client and server

Start with `tls.connect(host, port)` for a verified TLS client (uses the system CA bundle, SNI, and DNS/IP SAN verification by default; pass `ca_file:` for a custom CA, `client_cert:` + `client_key:` for mTLS, or `insecure: true` for local testing) and `tls.listen(port, cert_path, key_path, client_ca:)` for a TLS/mTLS server. Connections support `starttls(host, insecure:, ca_file:, client_cert:, client_key:)`, `read(max)`, non-allocating `read_into(buf, max)`, `read_all()`, `read_exact(n)`, `write(bytes)`, `write_str(s)`, `set_read_timeout(ms)`, `set_write_timeout(ms)`, and `close()`; HTTPS helpers automatically decode `Transfer-Encoding: chunked` and provide case-insensitive `header(name)`, and WSS clients generate random keys/masks and verify `Sec-WebSocket-Accept`:

<!-- check: compile -->
```avant
import std.tls

fn main {
  if conn = tls.connect("example.com", 443) {
    _ = conn.write_str("GET / HTTP/1.1\r\nHost: example.com\r\nConnection: close\r\n\r\n")
    if data = conn.read_all() {
      puts(data.size)
    }
    conn.close()
  }
}
```

<!-- check: compile -->
```avant
import std.tls

fn main {
  if srv = tls.listen(8443, "cert.pem", "key.pem") {
    while true {
      if conn = srv.accept() {
        if req = conn.read(4096) {
          _ = conn.write(req)
        }
        conn.close()
      }
    }
  }
}
```

#### TCP and STARTTLS

For protocols that negotiate TLS after a plain-text greeting (such as SMTP, IMAP, or PostgreSQL), open a plain TCP socket with `tls.connect_tcp` and upgrade it in place with `conn.starttls(host)`. On the server side, accept plain TCP with `listener.accept_plain()` and upgrade with `listener.upgrade_starttls(conn)`:

<!-- check: compile -->
```avant
import std.tls

fn main {
  if conn = tls.connect_tcp("127.0.0.1", 587) {
    _ = conn.write_str("STARTTLS\r\n")
    _ = conn.read(1024)
    switch conn.starttls("127.0.0.1", ca_file: "ca.pem") {
      case err: tls.TlsError { puts(err.message()) }
      else { _ = conn.write_str("hello over TLS\r\n") }
    }
    conn.close()
  }
}
```

#### HTTPS client and server

`tls.https_get(url)` and `tls.https_request(method, url, body:, headers:)` perform one-shot HTTPS requests; `tls.serve_https_conn(conn, handler)` serves an HTTP/1.1 request over an accepted TLS `Conn`:

<!-- check: compile -->
```avant
import std.tls

fn main {
  if resp = tls.https_get("https://example.com/") {
    puts(resp.status)
    puts(resp.body_text() ?? "")
  }
}
```

<!-- check: compile -->
```avant
import std.tls

fn main {
  if srv = tls.listen(8443, "cert.pem", "key.pem") {
    if conn = srv.accept() {
      _ = tls.serve_https_conn(conn, (req: tls.HttpsRequest) {
        tls.HttpsReply { status: 200, content_type: "text/plain", body: "hello ${req.path}".bytes }
      })
      conn.close()
    }
    srv.close()
  }
}
```

#### WebSocket over TLS (WSS)

`tls.wss_connect(url)` connects to a `wss://` endpoint and `tls.accept_wss(conn)` upgrades an accepted TLS `Conn`; both return a `WssConn` with `send_text` and `recv_text` (reassembling frames across multiple TLS records automatically):

<!-- check: compile -->
```avant
import std.tls

fn main {
  if ws = tls.wss_connect("wss://127.0.0.1:8443/ws", ca_file: "ca.pem") {
    _ = ws.send_text("ping")
    if reply = ws.recv_text() {
      puts(reply)
    }
    ws.close()
  }
}
```

### std.sqlite

`std.sqlite` embeds SQLite (vendored public-domain amalgamation, linked on demand only when a program imports `std.sqlite`). Every disk- or lock-touching call (`open`, `close`, `exec`, `prepare`, `step`, `reset`, `busy_timeout`) runs in blocking mode so database I/O never stalls GC safepoints or concurrent tasks. Cross-language measurements are in [BENCHMARKS.md](BENCHMARKS.md#stdsqlite).

#### Opening a database and running queries

Pass `":memory:"` for an in-memory database or a file path for a persistent one. Use `db.exec` for DDL/statements without parameters, and `db.prepare` + `bind_*` + `step` for parameterized queries (bind indices are 1-based; column indices are 0-based):

```avant
import std.sqlite

fn main {
  if db = sqlite.open(":memory:") {
    _ = db.exec("CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT, score REAL)")
    if ins = db.prepare("INSERT INTO users (name, score) VALUES (?, ?)") {
      _ = ins.bind_text(1, "Ada")
      _ = ins.bind_float(2, 99.5)
      _ = ins.step()
      _ = ins.close()
    }
    if q = db.prepare("SELECT id, name, score FROM users WHERE name = ?") {
      _ = q.bind_text(1, "Ada")
      while true {
        has_row = q.step() else e { break }
        if !has_row { break }
        puts("${q.col_int(0)} ${q.col_text(1)} ${q.col_float(2)}")   // => 1 Ada 99.5
      }
      _ = q.close()
    }
    _ = db.close()
  }
}
```

#### Prepared statements and types

| Method | Parameters / Result | Note |
| --- | --- | --- |
| `stmt.bind_null(i)`, `bind_int(i, v)`, `bind_float(i, v)`, `bind_text(i, v)`, `bind_blob(i, v)` | 1-based parameter index `i`, value; returns `SqliteError?` | binds SQL `NULL`, 64-bit `INTEGER`, `REAL`, `TEXT`, or `BLOB` (`Bytes`) |
| `stmt.bind_param_index(name)`, `stmt.col_index(name)` | `Int?` | look up 1-based named parameter index (e.g. `":id"`, `"@name"`) or 0-based result column index; `nil` if absent |
| `stmt.step()` | `Bool \| SqliteError` | `true` when a row is ready, `false` when done |
| `stmt.reset()` | `SqliteError?` | resets a prepared statement to re-bind and execute again in a loop |
| `stmt.column_count()`, `column_name(c)`, `is_null(c)` | 0-based column index `c` | inspect result columns |
| `stmt.col_int(c)`, `col_float(c)`, `col_text(c)`, `col_blob(c)` | 0-based column index `c` | read typed column values |
| `db.changes()`, `db.last_insert_rowid()` | `Int` | rows affected and last inserted rowid |

#### Transactions

`db.transaction { ... }` wraps a block in `BEGIN` / `COMMIT` and automatically issues `ROLLBACK` if the block returns a `SqliteError`:

```avant
import std.sqlite

fn main {
  if db = sqlite.open(":memory:") {
    _ = db.exec("CREATE TABLE items (n INTEGER)")
    _ = db.transaction(() {
      if st = db.prepare("INSERT INTO items (n) VALUES (?)") {
        for i in 1..4 {
          _ = st.bind_int(1, i)
          _ = st.step()
          _ = st.reset()
        }
        _ = st.close()
      }
    })
    if q = db.prepare("SELECT SUM(n) FROM items") {
      if has = q.step() {
        if has { puts(q.col_int(0)) }   // => 6
      }
      _ = q.close()
    }
    _ = db.close()
  }
}
```

#### File-backed WAL databases

For concurrent readers and writers on disk, set `busy_timeout` and enable write-ahead logging (`PRAGMA journal_mode=WAL`) right after `sqlite.open`:

<!-- check: compile -->
```avant
import std.sqlite

fn main {
  if db = sqlite.open("/tmp/app.db") {
    _ = db.busy_timeout(5000)
    _ = db.exec("PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;")
    _ = db.close()
  }
}
```

### std.msgpack

`std.msgpack` provides pure-Avant streaming MessagePack encoding (`msgpack.packer` / `msgpack.packer_into`), zero-copy streaming decoding (`msgpack.unpacker`), and bounded GC-managed DOM decoding (`msgpack.parse`), with zero C dependencies and no manual `close()` lifecycle.

#### Packing and DOM parsing

```avant
import std.msgpack

fn main {
  p = msgpack.packer()
  _ = p.start_map(1)
  p.write_str("n")
  p.write_int(42)
  if root = msgpack.parse(p.finish()), v = root.get("n") {
    puts(v.as_int() ?? 0)    // => 42
  }
}
```

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `msgpack.packer()`, `msgpack.packer_into(buf)` | optional `buf: Buf` | `Packer` | — | streaming encoder writing directly into an Avant `Buf` |
| `p.write_nil()`, `write_bool(v)`, `write_int(v)`, `write_u64(v)` | value | `Void` | — | picks shortest MessagePack encoding automatically |
| `p.write_f64(v)`, `write_str(s)`, `write_bin(b)` | value | `Void` | — | |
| `p.start_array(n)`, `p.start_map(n)` | `n: Int` | `Void \| MsgPackError` | `MsgPackError` | validates `0 <= n <= 2^32 - 1`; followed by `n` values (array) or `n` key/value pairs (map) |
| `p.finish()`, `p.to_bytes()`, `p.reset()` | — | `Bytes` / `Void` | — | snapshot encoded bytes or clear `Buf` for reuse |
| `msgpack.parse(data, max_bytes, max_nodes, max_depth)` | `data: Bytes`, defaults `64 MiB`, `1M`, `128` | `Node \| MsgPackError` | `MsgPackError` | bounded GC-managed DOM tree; rejects trailing bytes and invalid UTF-8 |
| `node.kind()`, `is_nil()`, `as_bool()`, `as_int()`, `as_u64()`, `as_f64()`, `as_str()`, `as_bin()` | — | typed optional | — | inspect DOM node value |
| `node.size()`, `at(i)`, `get(key)`, `key_at(i)`, `val_at(i)` | index or `String` key | `Int` / `Node?` | — | inspect arrays and maps |

#### Streaming decoding (`Unpacker`)

```avant
import std.msgpack

fn main {
  p = msgpack.packer()
  _ = p.start_array(2)
  p.write_str("ok")
  p.write_int(7)
  u = msgpack.unpacker(p.finish())
  if n = u.read_array_len(), s = u.read_str(), v = u.read_int() {
    puts("${n} ${s} ${v}")   // => 2 ok 7
  }
}
```

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `msgpack.unpacker(data)` | `data: Bytes` | `Unpacker` | — | zero-copy streaming decoder over `data` |
| `u.peek_kind()`, `u.remaining()` | — | `MsgPackKind \| MsgPackError` / `Int` | `MsgPackError` | inspect next tag or unread byte count |
| `u.read_nil()`, `read_bool()`, `read_int()`, `read_u64()`, `read_f64()` | — | `T \| MsgPackError` | `MsgPackError` | typed scalar reads (`read_f64` decodes both `float32` and `float64`) |
| `u.read_str(max_len)`, `u.read_bin(max_len)` | default `16 MiB` / `64 MiB` | `String \| MsgPackError` / `Bytes \| MsgPackError` | `MsgPackError` | bounded UTF-8 string and binary reads |
| `u.read_array_len()`, `u.read_map_len()`, `u.skip(max_depth)` | default `max_depth = 128` | `Int \| MsgPackError` / `Void \| MsgPackError` | `MsgPackError` | container headers and iterative depth-bounded skip |

`MsgPackError` is `invalid_data`, `eof`, `too_deep`, `too_large`, or `type_mismatch`.

### std.zlib

```avant
import std.zlib

fn main {
  if packed = "avant avant avant avant".bytes.compress(), back = packed.uncompress(), text = String.from_utf8(back) {
    puts(text)       // => avant avant avant avant
  }
}
```

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `bytes.compress` | — | `Bytes \| ZlibError` | `ZlibError` | |
| `bytes.gzip_compress` | — | `Bytes \| ZlibError` | `ZlibError` | RFC 1952 gzip |
| `bytes.gzip_compress_fast` | — | `Bytes \| ZlibError` | `ZlibError` | fast single-pass fixed-Huffman RFC 1952 gzip tuned for low-latency HTTP responses |
| `bytes.compress_parallel`, `bytes.gzip_compress_parallel` | — | `Bytes \| ZlibError` | `ZlibError` | parallel zlib / single-member RFC 1952 gzip using independent 256 KiB DEFLATE chunks joined at `SYNC_FLUSH` boundaries with combined Adler-32 / CRC-32; inputs under 512 KiB run sequentially |
| `bytes.gzip_uncompress` | — | `Bytes \| ZlibError` | `ZlibError` | RFC 1952 gzip |
| `bytes.deflate_raw(window_bits = 15)`, `bytes.deflate_raw_sync(window_bits = 15)` | `window_bits: Int` (`8..15`) | `Bytes \| ZlibError` | `ZlibError` | raw DEFLATE (RFC 1951); `deflate_raw_sync` terminates with a non-final `SYNC_FLUSH` empty stored block ending in `0x00, 0x00, 0xff, 0xff` (RFC 7692) |
| `bytes.inflate_raw(max_size = 16777216, window_bits = 15)`, `bytes.inflate_raw_sync(dict = "".bytes, max_size = 16777216, window_bits = 15)` | optional `dict: Bytes`, `max_size: Int`, `window_bits: Int` (`8..15`) | `Bytes \| ZlibError` | `ZlibError` (`too_large` / `invalid_data`) | raw DEFLATE decompression; `inflate_raw_sync` decodes a stripped `SYNC_FLUSH` message with an optional preset sliding-window dictionary |
| `bytes.uncompress` | — | `Bytes \| ZlibError` | a `ZlibError` | |
| `compress_into(buf)`, `uncompress_into(buf)` | `buf: Buf` | `Void \| ZlibError` | a `ZlibError` | write into a `Buf` |

`ZlibError` is `invalid_data` (not zlib's format, or a length that does not match) or `too_large` (the result would pass a `Buf`'s size limit). Memory running out inside zlib is no `ZlibError`: it stops the program, as any allocation does.

### std.lz4

`std.lz4` provides standard LZ4 frame compression (`lz4.compress` / `lz4.decompress`, interoperable with the `lz4` CLI, Kafka, and ClickHouse) and raw LZ4 block compression (`lz4.compress_block`, `lz4.compress_block_hc`, `lz4.decompress_block`), implemented in pure Avant with no external C dependency.

#### LZ4 frames and raw blocks

```avant
import std.lz4

fn main {
  if packed = lz4.compress("avant avant avant avant".bytes), back = lz4.decompress(packed), text = String.from_utf8(back) {
    puts(text)       // => avant avant avant avant
  }
}
```

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `lz4.compress(data, level)` | `data: Bytes`, `level: Int = 0` | `Bytes \| Lz4Error` | `Lz4Error` | standard LZ4 frame with content checksum; `0` = fast, `1..12` = HC |
| `lz4.decompress(data, max_size)` | `data: Bytes`, `max_size: Int = 67108864` | `Bytes \| Lz4Error` | `Lz4Error` | rejects outputs exceeding `max_size`, truncated frames, and trailing bytes |
| `lz4.compress_block(data)` | `data: Bytes` | `Bytes \| Lz4Error` | `Lz4Error` | raw LZ4 block with no frame header |
| `lz4.compress_block_hc(data, level)` | `data: Bytes`, `level: Int = 9` | `Bytes \| Lz4Error` | `Lz4Error` | raw LZ4-HC block (`level` `1..12`) |
| `lz4.decompress_block(data, max_size)` | `data: Bytes`, `max_size: Int` | `Bytes \| Lz4Error` | `Lz4Error` | raw block decompression bounded to `max_size` bytes |

`Lz4Error` is `invalid_data`, `too_large`, or `oom`.

### std.base64

```avant
import std.base64

fn main {
  enc = "avant".bytes.to_base64()
  puts(enc)                                    // => YXZhbnQ=
  if raw = enc.bytes.from_base64() {
    puts(String.from_utf8(raw) ?? "")          // => avant
  }
  token = "{\"alg\":\"HS256\"}".bytes.to_base64_url()
  puts(token)                                  // => eyJhbGciOiJIUzI1NiJ9
}
```

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `to_base64` | — | a `String` | — | encoding never fails |
| `from_base64` | — | `Bytes \| Base64Error` | a `Base64Error` on malformed input | |
| `to_base64_into(buf)`, `from_base64_into(buf)` | `buf: Buf` | `Void \| Base64Error` | as above | the `Buf` twins |
| `to_base64_url`, `from_base64_url`, and their `_into(buf)` twins | as above | as above | as above, and a `+` or `/` | the URL-safe alphabet without padding (`-` and `_` for `+` and `/`, no `=`), as JWT and URL tokens write it; the decoder takes the text with or without its padding |

### std.net

Blocking TCP and Unix domain sockets (`TcpConn`, `TcpListener`, `UnixConn`, `UnixListener`) plus `net.hostname()` with `read`, `read_into(buf)`, `read_exact(n)`, `write`, `accept(timeout_ms = -1)`, `set_read_timeout`, `set_write_timeout`, and `close`, with zero OpenSSL dependency. Combine with `Buf.push_u16_be/le`, `push_i32_be/le`, `push_i64_be/le`, `push_f64_be/le`, `Buf.consume(n)`, and `Bytes.read_u16_be/le`, `read_i32_be/le`, `read_i64_be/le`, `read_f64_be/le` for binary wire protocols.

<!-- check: compile -->
```avant
import std.net

fn main {
  if conn = net.TcpConn.connect("127.0.0.1", 6379, timeout_ms: 5000) {
    defer conn.close()
    _ = conn.set_read_timeout(5000)
    _ = conn.write("PING\r\n")
    if reply = conn.read(1024) {
      puts(reply.to_s())
    }
  }
}
```

### std.path

POSIX path manipulation helpers (`join`, `join_all`, `dirname`, `basename`, `ext`, `clean`, `is_abs`):

```avant
import std.path

fn main {
  puts(path.join("/usr/local", "bin/avant"))     // => /usr/local/bin/avant
  puts(path.clean("/a/b/../c/./d//"))            // => /a/c/d
  puts(path.dirname("/a/b/file.tar.gz"))         // => /a/b
  puts(path.basename("/a/b/file.tar.gz"))        // => file.tar.gz
  puts(path.ext("/a/b/file.tar.gz"))             // => .gz
}
```

### std.log

Structured logging (`Level`, `Logger`) with level filtering, ISO-8601 UTC timestamps, key-value text lines, and JSON-lines formatting:

```avant
import std.log

fn main {
  logger = log.Logger.new(min_level: log.Level.info, json: true)
  line = logger.format_line(log.Level.warn, "high latency", ["route": "/api"])
  puts(line.contains("\"level\":\"WARN\"") && line.contains("\"route\":\"/api\"")) // => true
}
```

### std.digest

```avant
import std.digest

fn main {
  puts(digest.crc32("123456789".bytes))              // => 3421780262
  puts(digest.sha256_hex("abc".bytes))               // => ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad
  puts(digest.sha256("abc".bytes).size)              // => 32
  part = digest.crc32("1234".bytes)
  puts(digest.crc32_update(part, "56789".bytes))     // => 3421780262
}
```

| Call | Parameters | Result | Errors | Note |
| --- | --- | --- | --- | --- |
| `digest.crc32(data)` | `data: Bytes` | `UInt32` | — | zlib's, gzip's and PNG's CRC-32 (the reflected polynomial `0xEDB88320`) |
| `digest.crc32_update(crc, data)` | `crc: UInt32`, `data: Bytes` | `UInt32` | — | the CRC of the bytes `crc` covered followed by `data`: a stream's CRC a piece at a time |
| `digest.crc32_range(data, start, stop)` | `data: Bytes`, `start: Int`, `stop: Int` | `UInt32` | traps if `start < 0`, `stop < start`, or `stop > data.size` | CRC-32 of the half-open slice `data[start..stop]` without copying or allocating |
| `digest.crc32_update_range(crc, data, start, stop)` | `crc: UInt32`, `data: Bytes`, `start: Int`, `stop: Int` | `UInt32` | traps if `start < 0`, `stop < start`, or `stop > data.size` | continues `crc` over `data[start..stop]` without copying or allocating |
| `digest.sha1(data)`, `sha1_hex(data)` | `data: Bytes` | `Bytes` (20B) / `String` (40 hex) | — | FIPS 180-4 SHA-1 (SHA-NI with portable fallback) |
| `digest.sha256(data)` | `data: Bytes` | `Bytes`, 32 of them | — | FIPS 180-4's SHA-256 |
| `digest.sha256_hex(data)` | `data: Bytes` | `String`, 64 lower-case hex digits | — | |
| `digest.xxh3_64(data)` | `data: Bytes` | `UInt64` | — | non-cryptographic 64-bit XXH3 (seed 0) |
| `digest.xxh3_64_seeded(data, seed)` | `data: Bytes`, `seed: UInt64` | `UInt64` | — | non-cryptographic 64-bit XXH3 with explicit seed |
| `digest.xxh3_128(data)`, `xxh3_128_hex(data)` | `data: Bytes` | `Bytes` (16B) / `String` (32 hex) | — | canonical big-endian 128-bit XXH3 |
| `digest.blake3(data)`, `blake3_hex(data)` | `data: Bytes` | `Bytes` (32B) / `String` (64 hex) | — | cryptographic BLAKE3 digest |
| `digest.blake3_keyed(key, data)` | `key: Bytes`, `data: Bytes` | `Bytes?` (32B) | — | keyed BLAKE3 MAC (`nil` if `key.size != 32`) |
| `digest.blake3_derive_key(context, material)` | `context: String`, `material: Bytes` | `Bytes` (32B) | — | BLAKE3 domain-separated key derivation |

A `String`'s bytes are `s.bytes`, no copy. Each call takes the fastest code the CPU runs, chosen once: CRC-32 folds 64 bytes at a time with carry-less multiplies (PCLMULQDQ; about 0.25 cycles a byte), with eight-table slicing for the rest and on a CPU without it (about 2 cycles a byte); SHA-256 uses the SHA instructions (about 2 cycles a byte) or C (about 14). The vendored code and its licences are in `runtime/third_party/NOTICE.md`.

### std.crypto

`std.crypto` provides HMAC-SHA256, HMAC-SHA1, PBKDF2-HMAC-SHA256, constant-time byte equality, AES-256-CBC, AES-256-GCM (AEAD), strict canonical DER ECDSA P-256 SPKI verification, and bcrypt (`$2a$`/`$2b$`/`$2y$`). OpenSSL (`-lcrypto`) is linked on demand only when a program imports `std.crypto`.

```avant
import std.crypto

fn main {
  key = "secret".bytes
  msg = "payload".bytes
  mac = crypto.hmac_sha256(key, msg)
  puts(mac.size)                                               // => 32
  puts(crypto.hmac_sha256_hex(key, msg))                       // => b82fcb791acec57859b989b430a826488ce2e479fdf92326bd0a2e8375a42ba4
  puts(crypto.hmac_sha1_hex("Jefe".bytes, "what do ya want for nothing?".bytes))  // => effcdf6ae5eb2fa2d27416d5f184df9c259a7c79
  puts(crypto.constant_time_eq(mac, crypto.hmac_sha256(key, msg)))  // => true
  if h = crypto.bcrypt_hash("s3cr3t", cost: 4) {
    puts(crypto.bcrypt_verify("s3cr3t", h))                    // => true
  }
}
```

| Call | Parameters | Result | Note |
| --- | --- | --- | --- |
| `crypto.hmac_sha256(key, data)`, `hmac_sha256_hex` | `key: Bytes`, `data: Bytes` | `Bytes` (32B) / `String` (64 hex) | RFC 2104 HMAC-SHA256 |
| `crypto.hmac_sha1(key, data)`, `hmac_sha1_hex` | `key: Bytes`, `data: Bytes` | `Bytes` (20B) / `String` (40 hex) | RFC 2104 HMAC-SHA1 (SHA-NI accelerated; RFC 6238 TOTP) |
| `crypto.pbkdf2_hmac_sha256(pw, salt, iters, len)` | `Bytes, Bytes, Int, Int` | `Bytes \| CryptoError` | RFC 2898 PBKDF2-HMAC-SHA256 |
| `crypto.aes_256_cbc_encrypt(key, iv, pt)` | 32B key, 16B IV, `Bytes` | `Bytes \| CryptoError` | OpenSSL 3 EVP AES-256-CBC (PKCS#7 padding, zero-copy output) |
| `crypto.aes_256_cbc_decrypt(key, iv, ct)` | 32B key, 16B IV, `Bytes` | `Bytes \| CryptoError` | OpenSSL 3 EVP AES-256-CBC (wipes plaintext buffer on error) |
| `crypto.aes_256_gcm_encrypt(key, nonce, pt, aad = "")` | 32B key, 12B nonce, `Bytes`, `Bytes` | `Bytes \| CryptoError` | OpenSSL 3 EVP AES-256-GCM; returns `ciphertext \|\| 16B tag` |
| `crypto.aes_256_gcm_decrypt(key, nonce, ct_tag, aad = "")` | 32B key, 12B nonce, `Bytes`, `Bytes` | `Bytes \| CryptoError` | Verifies 16B tag in constant time; wipes output on failure |
| `crypto.ecdsa_p256_verify_spki(pub_der, msg, sig_der)` | `Bytes, Bytes, Bytes` | `Bool` | Strict canonical DER SHA256withECDSA on P-256 (`prime256v1`) |
| `crypto.bcrypt_hash(password, cost = 12)` | `String`, `Int` (`4..31`) | `String \| CryptoError` | `$2b$` hash (OpenBSD `crypt_blowfish`, 72B / NUL truncation) |
| `crypto.bcrypt_verify(password, hash)` | `String`, `String` | `Bool` | Constant-time verify for `$2a$`, `$2b$`, and `$2y$` |
| `crypto.constant_time_eq(a, b)` | `a: Bytes`, `b: Bytes` | `Bool` | Returns `false` if sizes differ; compares every byte without short-circuiting |

#### Crypto benchmarks (AMD Ryzen 7 5700G, Linux x86-64, `--release` vs C `-O3`)

| Operation | Avant `std` | C Reference (OpenSSL 3 / `libxcrypt`) | Ratio |
| --- | ---: | ---: | ---: |
| `digest.sha1` (1 MiB, SHA-NI) | 2,245.6 MB/s | 2,299.1 MB/s (OpenSSL 3) | 97.7% |
| `crypto.hmac_sha1` (8B TOTP, SHA-NI) | 4,716,981 ops/s | 1,202,543 ops/s (OpenSSL 3) | 3.92× faster |
| `crypto.aes_256_cbc_encrypt` (16 KiB) | 1,108.2 MB/s | 1,170.1 MB/s (OpenSSL 3) | 94.7% |
| `crypto.aes_256_gcm_encrypt` (16 KiB) | 4,166.7 MB/s | 4,874.7 MB/s (OpenSSL 3) | 85.5% |
| `crypto.ecdsa_p256_verify_spki` | 15,576 ops/s | 16,033 ops/s (OpenSSL 3) | 97.2% |
| `crypto.bcrypt_verify` (cost 10) | 45.4 ms/hash (4.4 MiB RSS) | 39.6 ms/hash (`libxcrypt` asm) | 87.2% |
| Combined suite peak RSS | 11.18 MiB | 8.60 MiB | +2.58 MiB |

### std.bits

The 64-bit operations a CPU does in an instruction or two that no expression on `UInt64` writes: a multiply's high half, an add and a subtract that carry into the next word, a 128-by-64 division, rotations and reversals, as Go's `math/bits`. Each compiles to its instruction, no call. The bit counts are every integer's methods (`x.count_ones()`, `x.leading_zeros()`, `x.trailing_zeros()`).

```avant
import std.bits

fn main {
  p = bits.mul(18446744073709551615, 3)
  puts("${p.hi} ${p.lo}")                     // => 2 18446744073709551613
  s = bits.add(18446744073709551615, 1, 0)
  puts("${s.sum} ${s.carry}")                 // => 0 1
  d = bits.sub(0, 1, 0)
  puts(d.borrow)                              // => 1
  q = bits.div(p.hi, p.lo, 3)
  puts(q.quo)                                 // => 18446744073709551615
  puts(bits.rotate_left(1, -1))               // => 9223372036854775808
  puts(bits.len(255))                         // => 8
}
```

| Call | Result | Note |
| --- | --- | --- |
| `bits.mul(x, y)` | `bits.Product`: `hi`, `lo` | the full 128-bit product |
| `bits.add(x, y, carry)` | `bits.Sum`: `sum`, `carry` | `x + y + carry`; `carry` is 0 or 1 (another traps); chain the carry over words |
| `bits.sub(x, y, borrow)` | `bits.Diff`: `diff`, `borrow` | `x - y - borrow`; `borrow` is 0 or 1 |
| `bits.div(hi, lo, y)` | `bits.Quotient`: `quo`, `rem` | the 128-bit `(hi, lo)` over `y`; traps when `y` is 0 or `y <= hi` (the quotient would not fit) |
| `bits.rotate_left(x, k)` | `UInt64` | by `k` modulo 64, `k` an `Int`; a negative `k` rotates right |
| `bits.reverse(x)`, `bits.reverse_bytes(x)` | `UInt64` | the bits, the bytes, in reverse order |
| `bits.len(x)` | `Int` | the bits needed to write `x`: `64 - x.leading_zeros()` |

### std.simd

Portable, zero-allocation SIMD byte-vector value types lowered directly to LLVM vector IR with no C dependencies and no GC pointer fields. `U8x16` holds 16 unsigned bytes and `U8x32` holds 32 unsigned bytes in little-endian lane order. Unsigned lane comparisons return a `UInt64` bitmask with bit `i` set when lane `i` matches (pair with `.trailing_zeros()` or `.count_ones()`). On x86-64, `U8x16` compiles to baseline SSE2 instructions and `U8x32` compiles to AVX2 under `--cpu=v3` (or two SSE2 instructions on the baseline target, keeping shipped binaries portable).

```avant
import std.simd

fn main {
  v = simd.u8x16_load("hello world!!!!!".bytes, 0)
  mask = v.eq(simd.u8x16_splat(32))
  puts(mask.trailing_zeros())   // => 5
}
```

| Call | Result | Note |
| --- | --- | --- |
| `simd.u8x16_zero()`, `simd.u8x32_zero()` | `U8x16` / `U8x32` | all lanes `0` |
| `simd.u8x16_splat(b)`, `simd.u8x32_splat(b)` | `U8x16` / `U8x32` | broadcasts `b & 0xff` to every lane |
| `simd.u8x16_from_words(...)`, `simd.u8x32_from_words(...)` | `U8x16` / `U8x32` | builds a vector from little-endian `UInt64` words |
| `simd.u8x16_load(data, off)`, `simd.u8x32_load(data, off)` | `U8x16` / `U8x32` | single bounds-checked unaligned load from flat `Bytes` or sliced views; traps if out of range |
| `v.eq(w)`, `v.lt(w)`, `v.le(w)`, `v.gt(w)`, `v.ge(w)` | `UInt64` | unsigned per-lane comparison bitmask in the low 16 or 32 bits |
| `v.bit_and(w)`, `v.bit_or(w)`, `v.bit_xor(w)`, `v.bit_not()` | `U8x16` / `U8x32` | bitwise lane operations |
| `v.lane(i)` | `Int` | extracts unsigned byte `0..255` at lane `i`; traps if out of range |
| `v32.low16()`, `v32.high16()` | `U8x16` | splits a `U8x32` into its lower and upper 16 bytes |
| `v.add_u32(w)`, `v.bswap_u32()` | `U8x16` | portable wrapping 4×32-bit lane add and per-lane byte swap |
| `simd.cpu_features()`, `simd.cpu_has_*()` | `Int` / `Bool` | cached runtime CPUID feature bitmask and checks (`ssse3`, `sse41`, `sse42`, `pclmul`, `avx`, `avx2`, `bmi1`, `bmi2`, `sha`, `aes`); checks OSXSAVE/XGETBV for AVX/AVX2 and returns `0` when `AVANT_CPU_PORTABLE=1` |
| `v16.swizzle(idx)`, `v32.swizzle(idx)` | `U8x16` / `U8x32` | byte-table shuffle (`PSHUFB` / in-lane `VPSHUFB`); guard with `cpu_has_ssse3()` / `cpu_has_avx2()` |
| `simd.clmul_{00,01,10,11}(a, b)` | `U8x16` | 64×64→128 carry-less multiply (`PCLMULQDQ`); guard with `cpu_has_pclmul()` |
| `simd.sha256_{rnds2,msg1,msg2}(...)` | `U8x16` | SHA-256 hardware round and message-schedule ops (`SHA-NI`); guard with `cpu_has_sha()` |

Functions may be annotated with `@target_feature("ssse3")`, `@target_feature("avx2")`, or comma-separated feature names from `ssse3`, `sse4.1`, `sse4.2`, `pclmul`, `avx`, `avx2`, `bmi1`, `bmi2`, `sha`, `aes` (disallowed on `main` and non-functions). LLVM emits per-function `target-features` without raising the binary's configured ELF ISA requirement, and refuses to inline a higher-feature callee into a lower-feature caller; always guard calls with the matching `simd.cpu_has_*()` check.

### std.time

A `Time` is a point in time: `sec`, the seconds since 1970-01-01T00:00:00Z (UTC, negative before it), and `nsec`, the nanoseconds within that second. `time.now()` reads the wall clock (the module's functions are qualified by its last name, `time`, [Name clashes](#name-clashes)). Two times compare with `==`, `<` and the others and sort in order; `t.iso()` writes the RFC 3339 text in UTC and `time.Time.parse_iso(text)` reads it back, any offset taken into account. An interval is measured with the prelude's monotonic `now_ms()` and `now_us()`, since the wall clock can be set back.

```avant
import std.time

fn main {
  t = time.Time { sec: 1794994200, nsec: 0 }
  puts(t.iso())                                         // => 2026-11-18T09:30:00Z
  if u = time.Time.parse_iso("2026-11-18T10:30:00.25+01:00") {
    puts(u.iso())                                       // => 2026-11-18T09:30:00.25Z
    puts(t < u)                                         // => true
  }
  bad = time.Time.parse_iso("2026-02-30T00:00:00Z") ?? t
  puts(bad == t)                                        // => true
  start = now_ms()
  time.sleep_ms(20)
  puts(now_ms() - start >= 20)                          // => true
  puts(time.now().sec > 1700000000)                     // => true
}
```

| Call | Result |
| --- | --- |
| `time.now()` | the wall clock, now (`clock_gettime`'s `CLOCK_REALTIME`) |
| `time.Time { sec: s, nsec: n }` | the time `s` seconds and `n` nanoseconds after the epoch (`n` in 0 to 999,999,999) |
| `t.iso()` | `2026-11-18T09:30:00Z`: the date and time in UTC, with the fraction of a second when `nsec` is not 0 (up to nine digits, without the zeros that end them) |
| `time.Time.parse_iso(text)` | `Time?`: RFC 3339's `YYYY-MM-DDTHH:MM:SS`, a fraction of a second (more than nine digits are cut), then `Z` or an offset `+HH:MM` or `-HH:MM` (`t` and `z` in lower case too); `nil` for any other text or a field out of its range (April 31, a second 60) |
| `a < b`, `a == b`, `xs.sort()` | seconds first, then nanoseconds |
| `time.sleep_ms(ms)` | waits `ms` milliseconds (other tasks run meanwhile); a negative `ms` traps |
| `time.Duration` / `time.seconds(n)` | signed 64-bit nanosecond span (`nanos`, `micros`, `millis`, `seconds`, `minutes`, `hours`, `days`; `in_ms()`, `in_sec()`, `add`, `sub`, `scale`, `abs`, `to_s`, `time.sleep(d)`, `t.add(d)`, `t.sub(d)`, `t.diff(u)`) |

Time zones and calendar arithmetic are not in `std.time` yet.

### std.random

A `Random` is a seeded generator (xoshiro256**, seeded through SplitMix64): the same seed gives the same sequence, so a test fixes its order by fixing the seed; `random.Random.new()` takes its seed from the system's entropy, a new sequence each run. A program makes one and passes it where randomness is used; nothing draws from a hidden global one. A generator is not for secrets (its sequence follows from its state): `random.bytes(n)` reads the system's entropy itself, for keys, tokens and ids.

```avant
import std.random

fn main {
  rng = random.Random.new(42)
  deck = [1, 2, 3, 4, 5]
  deck.shuffle(rng)
  puts(deck.size)                    // => 5
  again = [1, 2, 3, 4, 5].shuffled(random.Random.new(42))
  puts(again == deck)                // => true
  puts(rng.int(6) < 6)               // => true
  die = rng.int(1, 7)
  puts(die >= 1 && die <= 6)         // => true
  puts(random.bytes(16).size)        // => 16
}
```

| Call | Result |
| --- | --- |
| `random.Random.new(seed)` | a generator; `seed` is any `Int` |
| `random.Random.new()` | a generator seeded from the system's entropy (`getrandom`) |
| `rng.int(n)` | an `Int` in `0..n`, each value equally likely; traps unless `n > 0` |
| `rng.int(lo, hi)` | an `Int` in `lo..hi` (`hi` excluded), each value equally likely; traps unless `lo < hi` |
| `rng.float()` | a `Float64` in `[0, 1)` |
| `rng.u64()` | the next 64 random bits |
| `xs.shuffle(rng)`, `xs.shuffled(rng)` | the array in a random order, in place or as a new array (Fisher–Yates) |
| `random.bytes(n)` | `n` bytes of the system's entropy, from no generator |

## Testing

A test file is a program that imports `std.testing` and returns `t.finish()` from `fn main: Int`; `avant test` finds the files, runs them in parallel and reports.

```avant
import std.testing

fn greet(name: String): String {
  "Hello, ${name}"
}

fn main: Int {
  t = testing.Test.new()
  t.check(greet("Ada") == "Hello, Ada", "greet uses the name")
  t.check_eq(greet(""), "Hello, ", "greet handles empty")
  t.finish()
}
```

<!-- check: output -->
```text
PASS greet uses the name
PASS greet handles empty
0 failed, 2 passed
```

Save it as `tests/test_greet.av` and run `avant test`. A failing check prints `FAIL` and its name and the file goes on, reporting every failure.

The verdict is the process status, not the words `PASS` and `FAIL`: `0` when every check passed, `1` when any failed, whatever `main` returns (a void `main`, or one that never calls `finish`, included).

Put the code under test in its own module and `import` it; a test sees its `pub` names only.

### Running tests

| Command | What it runs |
| --- | --- |
| `avant test` (or `avant t`) | every `test_*.av` under `tests/`, recursively |
| `avant test DIR` | the same walk, starting at `DIR` |
| `avant test FILE.av` | that file, even when its name does not match `test_*.av` |
| `avant test A.av B.av` | those files, and no directory walk |

With no path, `tests/` is relative to the nearest `avant.toml`, or to the current directory when there is none. The walk skips names that start with `.` and directories named `deps`. Results are sorted by path. An empty selection exits 1.

| Flag | Meaning |
| --- | --- |
| `--jobs N` | how many test processes run at once (default: the CPUs the process may use, as the thread pool counts them; `--jobs 1` runs one file at a time; `--jobs 0` is an error) |
| `--shard I/N` | run slice `I` of `N`, counted from 1; it does not launch the other slices. May be combined with `--jobs` |
| `--junit PATH` | write a JUnit report: one case per check `std.testing` records, one per file that records none, and one for a failed file whose checks all passed |
| `--name PATTERN` | run only the checks, `t.test` bodies and `t.parallel` bodies whose names contain `PATTERN` ([Choosing by name](#choosing-by-name)) |
| `--coverage` | instrument the tests, print a coverage table after the summary, write `coverage/lcov.info` |
| `--coverage-full-lines` | enable `--coverage` and print every uncovered line number without truncating at 40 characters |
| `--coverage-merge PATH` | enable `--coverage` and merge an external LCOV (`.lcov`/`.info`) or `.covmap` file into the report and `coverage/lcov.info` (repeatable) |
| `--mutate` | run MIR mutant-schemata mutation testing on project-local source files (respecting `[coverage] exclude`, skipping `tests/`, `deps/`, and `lib/std/`; parallel across `--jobs N`) and print the mutation score and any surviving mutants |
| `--mutate-all` | with `--mutate`, include stdlib and dependency files when `--mutate-filter` is not set |
| `--mutate-filter PAT` | with `--mutate`, restrict mutated source files to paths containing `PAT` (colon-separated) |
| `--mutate-limit N` | with `--mutate`, cap the number of mutants tested per test file (`0` for all) |
| `--mutate-timeout S` | with `--mutate`, per-mutant execution timeout in seconds (default `10`; timed-out mutants count as killed) |
| `--mutate-min PCT` | with `--mutate`, exit non-zero if the mutation score is below `PCT`% (`0..100`) |
| `--mutate-strict` | with `--mutate`, ignore `// mutate:equivalent(...)` and `// mutate:ignore(...)` source annotations to audit the raw unadjusted score |
| `--mutate-max-ignored N` | with `--mutate`, exit non-zero if ignored mutants exceed `N` |
| `--skip-exclusive` | leave out the files listed in `[test] exclusive` (required when `--shard` would include one) |
| `--only-exclusive` | run only the files listed in `[test] exclusive` (so the slices of a `--shard` run, each with `--skip-exclusive`, and this one together are every file once; not with `--shard` or `--skip-exclusive`) |
| `--file-limit SECONDS` | stop a test process that hangs or spins and fail its file: a file's compile, its serial run and each of its parallel tests have the limit each (default 900; 0 for none; `AVANT_TEST_FILE_LIMIT` sets it too). The limit is the CPU time of the process and everything it started, not the wall clock, so a loaded machine slows a test without failing it: a process is stopped when its tree has used that much CPU time, when nothing of it has moved (no CPU time used, no process started or ended) for 300 s or the limit if that is less, or when it has run four times the limit on the clock. The process's group gets `SIGTERM`, then `SIGKILL` five seconds later; the `FAIL` line says which, as `the test process used 900 s of CPU time (--file-limit)`. Once a minute the runner names on standard error the processes running longer than that |
| `-h`, `--help` | print the flags and exit 0 |

`--jobs=N`, `--shard=I/N`, `--junit=PATH`, `--name=PATTERN` and `--file-limit=SECONDS` work too. An unknown flag, or a `--`, is an error: test programs get no arguments.

For each file the runner prints its output in source order, then `ok tests/test_greet.av`, or `FAIL tests/test_greet.av:` and how its process ended (`the test process exited with status 1`, `the test process killed by signal 13 (Broken pipe)`, `the compile exited with status 1`, `the parallel test "other" killed by signal 11 (Segmentation fault)`); at the end, a total (`0 failed, 1 passed`). Its status is 1 when a file failed, nothing was selected, or the command was refused. Ctrl-C or `SIGTERM` stops every test process it started and removes its temporary files.

### Checks

`testing.Test.new()` holds the checks. Name each check after its case, so a `FAIL` line alone says what broke.

| Method | Passes when |
| --- | --- |
| `check(cond, name)` | `cond` is true |
| `check_eq(got, want, name)` | `got == want`, for any type that has `==` and prints ([Equality and order](#equality-and-order), [Printing](#printing)); on failure it prints both under the `FAIL` line |
| `check_nil(val, name)`, `check_some(val, name)` | `val.is_nil()` or `val.is_some()` on an optional `T?` |
| `check_ok(val, name)`, `check_err(val, name)` | `val` (`T \| E: Error`) holds its success value or its error |
| `check_void_ok(val, name)`, `check_void_err(val, name)` | `val` (`Void \| E: Error`) holds `Void` or its error |
| `fail(name)` | always records a failure with `name` |
| `golden(path, got)` | the bytes in the file `path` equal `got` ([Golden files](#golden-files)) |
| `run_golden(program, want)` | the program compiles (with `--debug`), exits 0, and prints exactly the bytes in the file `want` |
| `rejects(source, substring)` | compiling `source` fails, and the compiler's stderr contains `substring` |
| `temp_dir` | (not a check) a new, empty directory for files the test writes |
| `finish` | prints `N failed, M passed`; returns `0` when every check passed, `1` otherwise |

For a `Float64`, `check_eq` is IEEE's `==` (NaN equals nothing): compare with a tolerance in a `check` when that is what equality means.

Cases as a table: inputs and expected values in two arrays, checked in one loop.

```avant
import std.testing

fn greet(name: String): String {
  "Hello, ${name}"
}

fn main: Int {
  t = testing.Test.new()
  names = ["Ada", "Bo", "Cy"]
  wants = ["Hello, Ada", "Hello, Bo", "Hello, Cy"]
  for i in 0..names.size {
    t.check(greet(names[i]) == wants[i], "greet ${names[i]}")
  }
  t.finish()
}
```

<!-- check: output -->
```text
PASS greet Ada
PASS greet Bo
PASS greet Cy
0 failed, 3 passed
```

`t.temp_dir` returns a new directory at each call, inside the test's private temporary directory, removed at exit: a test never cleans up.

```avant
import std.testing
import std.fs

fn main: Int {
  t = testing.Test.new()
  dir = t.temp_dir()
  t.check((fs.write("${dir}/notes.txt", "hi") ?? -1) == 2, "write in temp_dir")
  t.finish()
}
```

<!-- check: output -->
```text
PASS write in temp_dir
0 failed, 1 passed
```

### Golden files

`golden` and `run_golden` compare against saved files byte for byte, trailing newline included. A missing file fails; nothing rewrites one: update it by hand after reading the new output.

<!-- check: skip needs want.txt, hello.av, hello.want and bad.av beside it; exercised by tests/cases/test_testing_docs.av -->
```avant
import std.testing

fn main: Int {
  t = testing.Test.new()
  t.golden("want.txt", "Hello Avant\n")
  t.run_golden("hello.av", "hello.want")
  t.rejects("bad.av", "unknown name")
  t.finish()
}
```

`run_golden` and `rejects` compile a program, so they need `AVANT_COMPILER` set to the compiler under test; `check` alone does not. Under `avant test` it is set for you: to the value you exported, else to the path of the `avant` running the tests.

### Serial and parallel tests

Checks written in the file, and bodies passed to `t.test`, run one at a time in source order. `t.parallel` bodies run after the file's serial work, each in a new process of the same binary, overlapping one another.

<!-- check: compile -->
```avant
import std.testing

fn main: Int {
  t = testing.Test.new()
  t.test("adds", () {
    t.check(1 + 2 == 3, "1+2")
  })
  t.parallel("other", () {
    t.check(true, "other")
  })
  t.finish()
}
```

Each such process runs only its parallel body and `main`'s code outside the bodies. Only `avant test` starts them: `avant run`, or the compiled program, runs every body once, in one process, in source order.

### Choosing by name

`avant test tests/test_greet.av --name empty` runs only the checks and the `t.test` or `t.parallel` bodies (whole) whose names contain `empty`, as plain case-sensitive text; a check inside a body goes by the body's name, and `main`'s code outside the bodies still runs. The JUnit report lists only the checks that ran.

A file where nothing matches is left out of the report and the total; a pattern that matches nothing in any selected file is an error: `--name nothing matches no check, test or parallel test in tests/test_greet.av`.

### Test settings

An optional `[test]` section of `avant.toml` adjusts the walk; paths are relative to the manifest.

```toml
[test]
dir = "tests"
exclusive = ["tests/test_bench.av"]
first = ["tests/test_slow.av"]
```

| Key | Meaning |
| --- | --- |
| `dir` | one directory, replacing the default `tests/` walk |
| `entry` | one file, replacing the walk (`dir` and `entry` together are an error) |
| `exclusive` | files that run alone, while no other test file is compiling or running. A string or a list |
| `first` | files that start before the others, in the listed order. A string or a list |

- A path on the command overrides `dir` and `entry`. There is no `jobs` key and no command string.
- `exclusive` suits a benchmark that needs a quiet machine; `first`, the slowest files, so they do not start last (a file runs once compiled).
- The lists do not discover files: on a command with no path, every listed file must be one of the discovered tests.
- `--shard` is an error when the selection contains an exclusive file, unless `--skip-exclusive` is passed; it picks its slice before `first` is applied, so `first` never moves a file between shards.
- With `--jobs 1`, `exclusive` changes nothing.

### Reports

**JUnit** (`--junit PATH`, off unless asked): a file that uses `std.testing` gives one `<testcase>` per check, named by the check; any other file one case, named by its path. A file that failed without a failed case (a signal, or a failing status with no failed check) adds a case named by its path whose failure message says how the process ended; a failed case named by its path carries the file's output. A byte XML cannot hold, there or in a check's name (a control character such as a colour escape, or non-UTF-8), is written `\xNN` (`\x1b`), so the report always parses.

**Coverage** (`--coverage`) compiles each selected file with counters, runs them, prints one table after the summary and writes `coverage/lcov.info` in the current directory (overwritten by each run). Use `--coverage-full-lines` (or `AVANT_COVERAGE_FULL_LINES=1`) to list all uncovered line numbers without truncating with `...`. Pass `--coverage-merge PATH` (repeatable) to fold external LCOV or `.covmap` files (for example from an external spec runner compiled with `AVANT_COVERAGE=1`) into the same table and `coverage/lcov.info`. When no test file compiles, the table is skipped instead of printing all-`0%` rows. Without `--coverage`, nothing is instrumented or written.

**Mutation testing** (`--mutate`) instruments user-written comparison (`==`/`!=`, `<`/`<=`, `>`/`>=`, string `switch` arms) and arithmetic (`+`/`-`, `*`/`/`) operations in target source files with a MIR mutant schema (skipping compiler-synthesized internal checks such as `Array.push` capacity checks, `for`-loop counters, and enum tag range checks) so each test file compiles once and mutants execute in parallel across `--jobs N` workers via `AVANT_MUTANT_ID`. Mutants that make the test exit non-zero or time out are counted as killed; across multiple test files, killed mutants are unioned and skipped in later files. Surviving mutants are reported with their `file:line:col`, function, and operator change. Use `--mutate-filter PAT` to target specific files, `--mutate-limit N` to bound runs, `--mutate-timeout S` for per-mutant timeouts, `--mutate-min PCT` to enforce a minimum score in CI, `--mutate-strict` to ignore annotations, and `--mutate-max-ignored N` to cap ignored mutants. Provably equivalent mutants and intentional exclusions can be annotated inline or directly above a statement with operator-scoped `// mutate:equivalent(<from> -> <to>): <reason>` (still executed and rejected if killed) or `// mutate:ignore(<from> -> <to>): <reason>` (skipped); stale or malformed annotations fail the run. An optional `[mutate]` section in `avant.toml` sets project defaults (`min`, `max_ignored`, `filter`).

By default the report covers each test file and what it imports. An optional `[coverage]` section widens that to whole directories, so a file no test loaded is listed at 0%:

```toml
[coverage]
include = ["src"]
exclude = ["tests", "deps"]
```

`include` and `exclude` are directories relative to the manifest (a string or a list; no globs), walked recursively for `*.av`, skipping names that start with `.`. A file under `exclude` is left out, test files too when `exclude` names `tests`. A file no test loaded has no branch map.

For a program instrumented on its own (the runner sets these itself):

| Variable | Read by | Effect |
| --- | --- | --- |
| `AVANT_COVERAGE=1` | the compiler | emit hit counters for this compilation (`0` turns it off) |
| `AVANT_COVERAGE_MAP` | the compiler | the path of the coverage map baked into the binary. Unset, `compile` writes it beside the binary as `OUT.covmap` (the program adds `OUT.covmap.hits` when it runs); `run` and `dump` keep it in their temporary directory |
| `AVANT_COVERAGE_LCOV` | the program | where it writes the LCOV report; `0` writes none. Unset: `coverage/lcov.info` |
| `AVANT_COVERAGE_REPORT` | the program | `0` hides the text table, `1` prints it. Unset, a program prints the table and the compiler's command line does not |
| `AVANT_COVERAGE_COLOR` | the table | `0` or `1` forces color; unset, it follows the terminal |

Several processes of one instrumented binary add into one shared map, and `avant test --coverage` merges every test into one report. `compile`, `run` and `dump` take no `--coverage` flag.

## Formatter

`avant format` (aliases: `avant fmt`, `avant f`) prints a file in the canonical style: two-space indent, `name: Type` (no space before the colon, one after), runs of blank lines collapsed to one. Comments and line breaks stay. Pass `--stdin` to format standard input.

```sh
avant format main.av            # print the canonical text
avant format src --write        # rewrite every file that changes
avant format . --check          # CI: list files that would change, exit 1 if any
```

- A path is a `.av` file or a directory, walked like `avant test` walks `tests/` (names starting with `.` and directories named `deps` are skipped, and a symbolic link to a directory is not followed). When `--check` or `--write` is given with no paths, it defaults to `.`.
- With one file and no flag, the text goes to stdout. `--check` writes nothing, prints `would change PATH` per file (`canonical` when none would), and exits 1 if any would.
- The formatter works on tokens (no parsing, typechecking or imports), so it formats a file that does not compile yet; it is never part of a build.
- A file that does not lex is reported and left alone (status 1); the others are still formatted. A usage error (no path, an unknown flag, `--check` with `--write`, several files without either) exits 1.

## Command line

```sh
avant run app.av                   # compile and run
avant run app.av -- input.txt      # the program's arguments go after --
avant compile app.av               # build ./app
avant compile app.av --release     # optimized
avant test                         # run tests/
avant format . --check
```

### Commands

| Command | Short | What it does |
| --- | --- | --- |
| `avant run FILE.av [-- ARGS...]` | `avant r`, or just `avant FILE.av` | compiles to a temporary binary and runs it; exits with the program's status |
| `avant compile FILE.av [OUT]` | `avant c` | builds a binary: `OUT`, or the file's name without `.av`. Prints `compiled to OUT` |
| `avant test [PATH...]` | `avant t` | runs test files ([Testing](#testing)) |
| `avant check PATH...` | | typechecks one or more `.av` files or directories without codegen or linking |
| `avant format PATH...` | `avant fmt`, `avant f` | prints or rewrites files in the canonical style (`--check`, `--write`, `--stdin`; [Formatter](#formatter)) |
| `avant fetch [DIR] [--update]` | | downloads a project's dependencies ([Packages](#packages)) |
| `avant bind HEADER.h` | `avant b` | prints a `lib` block for a C header ([avant bind](#avant-bind)) |
| `avant dump FILE.av` | `avant d` | prints the program's mid-level IR without linking |
| `avant help` | `-h`, `--help` | the usage text |
| `avant version` | `--version` | the version and the commit the binary was built from, as `avant 0.70.0 (commit bee9e27…)`; `, with uncommitted changes` when its `compiler/`, `lib/` or `runtime/` differed from that commit |

`FILE.av` is always one root file; the compiler follows its imports. Flags for `run` and `compile`:

| Flag | Meaning |
| --- | --- |
| `--debug`, `--release` | the [build mode](#build-modes) (`--final` is another spelling of `--release`) |
| `--cpu=LEVEL` | the x86-64 level of the generated code: `baseline`, `v2`, `v3`, `v4` or `native` |
| `--lib NAME` | link a system library, or `--lib PATH` a library file ([Linking C code](#linking-c-code)); `--lib=NAME` is the same |
| `--cc FILE.c` | compile and link a C file, or link a `.o` |
| `--keep-tmp` | keep the command's [temporary files](#temporary-files) and print where |

Options may sit before or after the file, up to `--`.

### Build modes

| | `--debug` | `--release` |
| --- | --- | --- |
| Chosen by default for | `avant run`, `avant test` | `avant compile` |
| Optimization | none (LLVM `-O0`, its fast instruction selector) | full (`-O3`) |
| Compiles | fastest | about 1.5 times `--debug` on a small program, three and a half times on a very large one |
| Use it for | the edit-and-run loop | **anything you keep, measure or ship** |

- **Time a program only with `--release`** (`avant run` builds at `-O0`; `avant compile` builds `--release`); the [Benchmarks](#benchmarks) use `--release --cpu=v3`.
- An explicit flag wins over the verb's default; no environment variable selects the mode.
- Every option that takes a value takes it either way: `--cpu=v3` or `--cpu v3`, `--jobs=4` or `--jobs 4`.
- The language is the same in every mode: bounds, overflow and conversion checks are never off, and the collector is precise in both.
- `--cpu`: `compile` targets `v2` by default (every x86-64 processor of the last decade); `run` and `test`, the machine's highest level. `--cpu=v3` (AVX2) is for recent hardware only; `native` is this machine exactly.

### Program arguments

Arguments after `--` are the program's. `process.args()` ([std.process](#processes-and-environment)) returns the program's name at index 0 and the arguments from index 1.

<!-- check: run args=hello -->
```avant
import std.process

fn main: Int {
  args = process.args()
  if args.size > 1 {
    puts(args[1])      // => hello
  }
  0
}
```

```sh
avant run prog.av -- hello
```

`avant run` exits with the program's own status: what `main` returned, 128 + N when signal N killed the program, 127 when it could not be started. `--avant-threads=N` among a program's arguments sets its [thread pool](#the-thread-pool)'s size and is not passed on; every other argument is.

### Compile errors

Compile errors go to stderr with a stable code, the offending line and a caret; the compiler exits non-zero.

A message names a type as a program writes it: a `std` module's type with the module's name (`cannot assign sync.Mutex(Int) to String`, `json.JsonBuilder.end: nothing open`), the prelude's types bare.

<!-- check: error -->
```avant
fn main {
  count = 3
  puts(cuont)
}
```

<!-- check: stderr -->
```text
error[E4001]: unknown name cuont (did you mean `count`?)
  --> main.av:3:8
3 |   puts(cuont)
  |        ^
```

- The compiler recovers per statement: one run reports every independent mistake, in every function and imported file, up to 20 errors. With several, it ends with `error: aborting due to N previous errors`, past the cap with `error: and M more errors (limit 20)`.
- A mistake is reported once: what reads a value whose type already failed (an operator, a call, a condition, a later use of its name) adds no error. Where an operand does not fit, the message is its reader's: `px = pa + pn` with an `Int32` and an `Int` says `binary operator expects matching types, got Int32 and Int`; `n: UInt32 = -1` says `a negative literal does not fit in UInt32`.
- A syntax error names what the parser expected and found, in source terms: ``error[E2004]: expected `{`, found a string``.
- An unknown name gets at most one suggestion, in scope there (a local, field, method, constant, function, type, enum member or builtin method), the nearest by spelling: at most a third of the letters changed (a swap counts as one change, a case change as half), never the whole name; a tie goes to what the compiler would find first (a local, then a field, a method, a constant, a function), then alphabetically. A wrong argument count gets no suggestion.
- A call whose arguments fit no function of that name says what it takes: `add takes 2 arguments, given 1: add(a: Int, b: Int): Int`; with several, each signature. Two that fit equally are named both: ``ambiguous call to f: f(a: Int, b: Int?): Int and f(a: Int?, b: Int): Int both match``.
- A use of an optional as its value, and `x == nil`, say how to open it: ``cannot read field size on String?; open it with `if v = s`, `s ?? fallback` or `s?` ``.
- The code's first digit names the phase: `E1xxx` lexer, `E2xxx` parser, `E3xxx` type resolution, `E4xxx` checker, `E5xxx` module loader, `E6xxx` macro expansion.

Run-time failures are [traps](#traps).

### Temporary files

`compile`, `run`, `test`, `fetch` and `bind` keep every intermediate file (IR, objects, logs, test binaries) in one private directory, `avant-XXXXXX` under `$TMPDIR` (or `/tmp`), removed when the command exits, also on an error, Ctrl-C, `SIGTERM`, `SIGHUP`, a closed pipe (`SIGPIPE`, as in `avant test | head`) or a crash (`SIGSEGV`, `SIGBUS`, `SIGFPE`, `SIGILL`, `SIGABRT`), the process still dying by the signal; only `kill -9` leaves it behind. The tools the compiler runs (`cc`, `git`) and the programs `run` and `test` start get it as their `TMPDIR`.

`--keep-tmp` keeps the directory for debugging and prints its path. A program run on its own keeps its directory with `AVANT_KEEP_TMP=1`.

### Environment variables

**None needs to be set.**

| Variable | Effect |
| --- | --- |
| `TMPDIR` | where the private temporary directory is created |
| `AVANT_KEEP_TMP=1` | a program keeps its temporary directory (`--keep-tmp` sets it for the processes a command starts) |
| `AVANT_COMPILER` | the compiler that `run_golden` and `rejects` use in tests ([Golden files](#golden-files)); `avant test` passes a value you exported to the tests as it is, and its own path when there is none |
| `AVANT_ROOT` | another place to find the runtime and the standard library, instead of beside the `avant` binary |
| `CC` | the C compiler (a path) that links a program and compiles its C, instead of `cc`; any linker works (GNU ld, mold, lld), since the compiler links the runtime's hot thread-locals' object last, and a program linked another way that misplaces them stops before `main` with a message |
| `AVANT_VERIFY=1` | the verify mode: a compile also runs the compiler's verifier on the final MIR and LLVM's verifier on the generated IR, and refuses a program either rejects with its message (a compiler defect); `avant test` turns it on for what it compiles and runs |
| `AVANT_HEAP_MAX_MB`, `AVANT_GC_STATS`, ... | the collector, read by your program ([Collector settings](#collector-settings)) |
| `AVANT_COVERAGE*` | coverage ([Reports](#reports)) |

## Coming from another language

Where Avant differs on purpose. The reason for each choice, and for each one considered and set aside, is in the design contract, [DESIGN.md](DESIGN.md), with the numeric rules in one place and what safe code cannot do.

### The deliberate differences

| If you expect | Avant does | What that buys |
| --- | --- | --- |
| exceptions, `try`/`catch` | failures are values in the result type, opened with `?`, `??` and if-assign ([Errors](#errors)) | a signature shows everything that can come out; no hidden control flow |
| `null` in any reference | absence only in `T?`, which must be opened ([Nil and unions](#nil-and-unions)) | no null error at run time |
| a 32-bit `int` that wraps | `Int` is 64-bit and overflow traps; `&+` wraps on request; `Int32` is for dense storage ([Numbers](#numbers)) | a wrong number never passes silently |
| numbers that convert themselves | no implicit conversion, between widths or to floats ([Conversions](#conversions)) | no silent truncation or precision loss |
| integer division that floors (Python's `//`, Ruby's `/`) | `/` truncates toward zero and `%` follows the dividend, as in C, Go and Rust | the hardware's division, and C's |
| `1..10` including 10 (Crystal, Ruby, Kotlin) | `..` excludes its end, `..=` includes it ([For](#for)) | ranges match zero-based indexes |
| truthiness: `if n`, `if list` | conditions are `Bool`; `if v = x` opens an optional ([Conditions that bind](#conditions-that-bind)) | zero, empty and absent are never mixed up |
| inheritance, virtual methods, interface values | none: composition, interfaces as compile-time bounds, unions ([No inheritance](#no-inheritance)) | every call is direct, every layout known |
| `mutating` or `&mut self` on methods that change a struct | a method may change its struct receiver; an argument is a copy ([Structs](#structs)) | Go's pointer receiver, taken automatically |
| strings of characters | strings of bytes; `.chars` or `.code_points()` when you want code points ([Bytes, not characters](#bytes-not-characters)) | constant-time `size` and indexing |
| a missing hash key that raises, or reads as zero | `h[k]` is `V?` ([Hashes](#hashes)) | absence is handled where it happens |
| hashes that remember insertion order | they do, for every key type ([Hashes](#hashes)) | output that does not depend on the hash's per-process seed |
| members public by default | functions, types, methods and fields are private to their module unless `pub` ([Visibility](#visibility)) | a module's surface is what it says it is |
| `let`, `var`; a `const` inside a function; global variables | `=` declares or assigns; `const` is a module's named value, and a module has no variables ([Names and scope](#names-and-scope), [Constants](#constants)) | no state shared by accident |
| `Array<Int>`, `[]int`, `Vec<i32>` | `Array(Int)`; a single capital letter in a signature is a type parameter ([Generics](#generics)) | it parses without knowing types, where `<` and `>` could be comparisons |
| `return` inside a lambda returning from the lambda | the same, also in a lambda a builtin inlines (`xs.each (x) { ... }`); `for` is the loop that leaves the function early ([Lambdas given to builtins](#lambdas-given-to-builtins)) | one meaning of `return` |
| a panic caught per request by the server | a trap in an `std.http` handler fails its request (500) and the server goes on; a trap in a C callback it made, or the runtime's own stop, still ends the process, so run servers under a supervisor too ([Traps](#traps)) | no unwinding machinery: the handler's frames are dropped |
| one optimized build (Go) | two modes: `--debug` for the edit-and-run loop, `--release` for the rest, and only it is timed ([Build modes](#build-modes)) | a fast edit-and-run loop |
| a power operator `**` | none; `x.pow(y)` ([Floats](#floats)) | one operator fewer, with its own precedence and types |
| `async`/`await` | OS threads and blocking calls: `spawn`, `.parallel`, channels ([Concurrency](#concurrency)) | no function coloring |

### By language

- **Crystal and Ruby.** Yours already: `puts`, `size`, `push`, `nil`, blocks, `initialize` and `.new`, `Array(Int)`, `T?`, unions, `lib` and `fun`. Different: braces instead of `end`; `..` excludes its end and there is no `...`; no exceptions, no inheritance, no mixins; `Int` is 64-bit; `String#size` counts bytes; `h[k]` returns `V?` instead of raising; methods are private unless `pub`; macros are `quote` and a field walk, not a language.
- **Go.** Yours already: structs with methods, byte strings, errors as values, no inheritance, channels, a 64-bit `int`. Different: an error is a member of the result type, passed up with `?` instead of `if err != nil`; overflow traps instead of wrapping; a missing key is `nil`, not a zero value; there are no interface values; what a task captures is checked, where a goroutine shares anything.
- **Rust.** Yours already: `T?` is `Option<T>`, `T | E` is `Result<T, E>`, `?` propagates, `..` is exclusive, payload-carrying enums with exhaustive `switch` match `enum` + `match`, generics are monomorphized with trait-like bounds, things are private by default. Different: a garbage collector instead of ownership, so no lifetimes and no borrow checker; no trait objects; overflow traps in release builds too.
- **JavaScript, TypeScript and Python.** Yours already: `${}` interpolation, closures that capture by reference, no semicolons, types you rarely write. Different: compiled ahead of time and statically typed; integers are integers (`7 / 2` is `3`); no truthiness, no `undefined`, no exceptions; strings are bytes; threads instead of an event loop.
- **C and C++.** Yours already: braces, value structs, most of the operator precedence, C libraries one `lib` block away. Different: no manual memory, no headers, no preprocessor, no implicit conversions; `&`, `^` and `|` bind tighter than comparisons, so `x & 1 == 0` is `(x & 1) == 0`; what is undefined behavior in C (overflow, an index out of bounds) is a trap.
- **Java, C#, Kotlin and Swift.** Yours already: classes as references, a collector, generics, optionals (Kotlin, Swift), value structs (C#, Swift). Different: no inheritance and no interfaces as values; no exceptions; `Int` is 64-bit where `int` is 32; an optional is opened with if-assign, `??`, and `?.` (no `!!`).

## Not built yet

What is missing, also said beside each feature it limits. **Decided**: designed, to be built. **Planned**: wanted, design open. **Not started**: no work yet.

| Missing | Status | Today |
| --- | --- | --- |
| `parallel { }` as a statement, with no receiver | decided | `.parallel` on an array |
| Platforms other than Linux x86-64 with glibc (musl, ARM, macOS, Windows) | not started | |
| Language server (LSP) | not started | Tree-sitter grammar, VS Code/Neovim/Zed extensions, `avant check`, `avant format`, and compile errors with positions |

## Benchmarks

One server (AMD EPYC 7351P, boost off at 2.4 GHz), Avant 0.81.0 `--release --cpu=v3` on 2026-12-18 (the other languages' LangArena runs 2026-11-14; other HTTP/WS/GC reference rows 2026-12-02); peak memory is `ru_maxrss`.

How each number was taken, the per-task tables, where Avant loses, standard library (`std.sqlite`, `std.tls`) benchmarks, and every note: [BENCHMARKS.md](BENCHMARKS.md).

### LangArena

| Language | 50 tasks (s) | Average peak memory | time × Avant | peak memory × Avant | time, geometric mean × Avant |
| --- | ---: | ---: | ---: | ---: | ---: |
| Avant | **79.712** | 24.1 MB | 1.00× | 1.00× | 1.00× |
| C (Clang) | 138.008 | **23.0 MB** | 1.73× | 0.95× | 1.79× |
| C (GCC) | 143.231 | 23.0 MB | 1.80× | 0.95× | 1.86× |
| Rust | 137.709 | 29.3 MB | 1.73× | 1.22× | 1.82× |
| Crystal | 194.527 | 65.2 MB | 2.44× | 2.71× | 2.76× |
| Go | 311.401 | 62.8 MB | 3.91× | 2.61× | 3.36× |

### The second half (52 additional tasks)

52 held-out tasks covering services, large long-lived heaps, indexes, databases, text/UTF-8, serialization, interpreters, simulation, media, and concurrency (Avant 0.81.0 on 2026-12-18, reference languages on 2026-12-15, median of 3 rounds; per-task table and combined 102-task totals in [BENCHMARKS.md](BENCHMARKS.md#the-second-half-52-additional-tasks)).

| Language | 52 tasks (s) | Average peak memory | time × Avant | peak memory × Avant | time, geometric mean × Avant | Combined 102 tasks (s) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Avant | **83.511** | 43.4 MB | 1.00× | 1.00× | 1.00× | **163.223** |
| C (Clang) | 89.566 | 40.5 MB | 1.07× | 0.93× | 1.05× | 227.574 |
| Rust | 89.639 | **38.0 MB** | 1.07× | 0.87× | 1.04× | 227.348 |
| C (GCC) | 91.268 | 40.5 MB | 1.09× | 0.93× | 1.07× | 234.499 |
| Crystal | 116.457 | 56.4 MB | 1.39× | 1.30× | 1.35× | 310.984 |
| Go | 121.751 | 54.2 MB | 1.46× | 1.25× | 1.37× | 433.152 |

### HTTP servers

| Server | No pipelining (requests per second) | Peak memory | 16 pipelined (requests per second) | Peak memory |
| --- | ---: | ---: | ---: | ---: |
| Avant (`std.http`) | 352,960 | 3.8 MB | **4,174,777** | 4.2 MB |
| C (h2o) | 339,779 | 9.6 MB | 1,601,605 | 10.7 MB |
| Rust (std, thread per connection) | 345,557 | 7.0 MB | 1,730,916 | 19.1 MB |
| Rust (hyper) | 352,456 | 13.1 MB | 3,948,764 | 29.1 MB |
| Go (`net/http`) | 184,273 | 30.0 MB | 426,660 | 80.9 MB |
| Go (fasthttp) | 341,769 | 18.0 MB | 3,443,206 | 28.2 MB |
| Crystal (`HTTP::Server`) | 162,739 | 34.8 MB | 298,873 | 105.9 MB |
| Valk (`http.serve_fast`) | 320,905 | 23.0 MB | 3,800,142 | 83.2 MB |

### WebSocket servers

| Server | Messages per second | Peak memory |
| --- | ---: | ---: |
| Avant (`std.http`) | 79,792 | 4.5 MB |
| C (h2o) | 71,798 | 9.0 MB |
| Rust (std, thread per connection) | **88,843** | 2.6 MB |
| Go (`net/http`) | 53,492 | 11.4 MB |
| Crystal (`HTTP::Server`) | 63,826 | 11.4 MB |

### Garbage collector

Valk's collector suite (`bench/valk-gc/`), as Valk ships it for Valk, Go, D and C#, with Avant (`--release`, 2026-12-18, release 0.81.0), Crystal and Java ported: seven scenarios in one process, each scenario's own time, the median of 7 runs, the whole machine.

| Language | 1 short-lived (ms) | 2 stable collects (ms) | 3 build chain (ms) | 4 free chain (ms) | 5 mutate links (ms) | 6 churn + live (ms) | 7 tree churn (ms) | whole process (s) | peak memory (MB) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Avant | **38.7** | 5.10 | 206 | **0.470** | **16.9** | 34.4 | 140 | **0.522** | 85.7 |
| Valk | 39.9 | **0.865** | **171** | 85.5 | 21.1 | **19.7** | **110** | 0.535 | 81.1 |
| Go | 371 | 16845 | 272 | 278 | **16.9** | 327 | 801 | 19.090 | **44.3** |
| D | 452 | 5179 | 462 | 27.9 | 23.6 | 303 | 794 | 7.432 | 160.9 |
| C# | 226 | 9385 | 591 | 75.3 | 32.6 | 124 | 408 | 11.110 | 156.6 |
| Crystal | 336 | 3753 | 326 | 6.59 | 26.6 | 108 | 284 | 5.015 | 185.7 |
| Java | 147 | 16088 | 417 | 20.8 | 25.0 | 119 | 225 | 17.354 | 254.6 |

## Goals

Beginners welcome, advanced programmers not blocked, memory managed, errors as values. Simplicity is non-negotiable, and so is not choosing between productivity and speed.

The bars are measurable, and [LangArena](#langarena) is the public scoreboard:

| Goal | Bar |
| --- | --- |
| Expressiveness | Crystal's density: as little syntax as Crystal to say the same thing |
| Run time and memory | **C and Rust, one to one**: against the best language on each task, a median of 1.0× or better and no task above 1.5× |
| The floor | never behind Crystal or Go, the other compiled, garbage-collected languages, on any task, in time or in memory |
| HTTP | at least as fast as the fastest server measured on the same machine |
| Interop | C libraries usable with little ceremony |
| Concurrency | built in, and obvious |

Where Avant stands, each gap a defect until fixed:

- **Performance and memory** (LangArena, HTTP/WebSockets, GC, `std.sqlite`, `std.tls`): see the current release numbers in [Benchmarks](#benchmarks) and [BENCHMARKS.md](BENCHMARKS.md) (including [Where Avant loses](BENCHMARKS.md#where-avant-loses) and [What allocation costs today](#what-allocation-costs-today)).
- **Expressiveness**: Avant's LangArena sources are 5,186 lines to Crystal's 4,220 (22.9% more), steadily closing toward Crystal's density.

Avant is not a better TypeScript, a borrow-checker language, a dynamic language with types bolted on, or a research language.

## Installation in depth

### Installer options

```sh
curl -fsSL https://github.com/avant-lang/avant/releases/latest/download/install.sh | bash
bash install.sh v0.41.0             # a specific version
bash install.sh --no-modify-path    # do not edit shell configuration
```

The script downloads the release archive, checks its SHA-256, installs it into `~/.avant`, adds it to `PATH` in your shell's configuration, and compiles and runs a hello program to prove the install.

| Option | Effect |
| --- | --- |
| a version argument (`v0.41.0`), or `AVANT_VERSION` | install that release instead of the latest |
| `--no-modify-path` | leave shell configuration alone and print the `PATH` line to add |
| `AVANT_INSTALL` | install into another directory than `~/.avant` |

Running it again updates in place. It refuses, with a message, anything but Linux x86-64 with glibc (musl included), and needs `curl`, `tar`, and `sha256sum` or `shasum`.

### Manual install

Download `avant-linux-x86_64.tar.gz` from [Releases](https://github.com/avant-lang/avant/releases), extract it anywhere, and put the `avant-linux-x86_64` directory on your `PATH`. Keep its files together: the compiler finds the standard library and the runtime beside itself. `avant version` prints the release and commit, from the archive's `versions.txt`.

### Requirements

| Need | For | Install |
| --- | --- | --- |
| Linux x86-64, glibc 2.38 or newer | everything | Ubuntu 24.04, Debian 13, Fedora 39, or later |
| a C compiler and the C library's development files | linking every program (and C interop) | `sudo apt install gcc libc6-dev`, or `sudo dnf install gcc glibc-devel` |
| `git` | `avant fetch` only | |
| libclang 20 | `avant bind` only | `sudo apt install libclang1-20` |

Nothing else, and no environment variable. The archive holds `avant` with LLVM 22 linked in (it links with `cc`), `avant-bind`, the standard library, the runtime with PCRE2 and the other C libraries inside, `examples/` (the runnable programs this page points to), `versions.txt` (what `avant version` prints), Avant's `LICENSE`, and `third_party/` with those C libraries' notices and licenses.

## Contributing

Avant's compiler is written in Avant and is built by a published release of itself. How it works, building it from source, the gate and the suite, and how this README's examples are checked are in [CONTRIBUTING.md](CONTRIBUTING.md). The rules a change to the language keeps, and the reasons for its choices, are in [DESIGN.md](DESIGN.md).

## License

[MIT](LICENSE).
