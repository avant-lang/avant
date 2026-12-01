# Avant benchmarks

The full measurements behind the four tables of the README's [Benchmarks](README.md#benchmarks) section: how each number was taken, the per-task tables, where Avant loses, the peak memory read two ways, and the notes needed before quoting any of them.

## Contents

- [LangArena](#langarena)
- [Where Avant loses](#where-avant-loses)
- [HTTP and WebSocket servers](#http-and-websocket-servers)
- [Reading these numbers](#reading-these-numbers)
- [Garbage collector](#garbage-collector)

Each table names its machine and day (all on a server, AMD EPYC 7351P, with boost off). Every language is an optimized build; losses are printed as plainly as wins. Read [Reading these numbers](#reading-these-numbers) before quoting any.

## LangArena

[LangArena](https://github.com/kostya/LangArena) runs the same tasks in many languages. Seconds, lower is better; **bold** is the best of the five. Each task is one process: wall-clock time and peak memory (`ru_maxrss`, and the exact peak beside it, below), read by `/usr/bin/time` under LangArena's harness for the others, by a spawner without a wrapper's start-up for Avant. The server: AMD EPYC 7351P (Zen 1, 16 cores, 32 threads), boost off at a fixed 2.4 GHz, governor `performance`. Avant: 2026-12-01, release 0.53.0, `--release --cpu=v3`, the median of 5 rounds with the whole machine held and otherwise idle, each round with the task's code at another of five addresses (0, 16, 32, 48 and 448 bytes later: three of them move each loop within its 64-byte line, with innermost loops aligned to 16 bytes there, one moves the code by whole lines; the runtime's C code moves with the program's), so no single address decides a number; all 50 checksums correct; the others: 2026-11-14. Since release 0.52.0's tables every number is taken by the same method; the comparison below measures release 0.52.0 by the same method in the same session.

**The Avant build** is release 0.53.0 as users download it: the release job's build on Ubuntu 26.04, LLVM 22.1.8 for the compiler and its clang for the runtime, for the baseline x86-64. The numbers were measured with the same source built on this server with the same toolchain, which builds release 0.52.0's published compiler byte for byte.

**Peak memory, two ways.** `ru_maxrss` is the kernel's high-water mark of a process's resident memory, as every earlier table gave it (the others' from their 2026-11-14 runs, Avant's from the rounds of its times). The exact peak is the largest resident size the process reaches, read by `tools/la-run.c -p`: every system call that can lower the resident size waits until the process's resident size is read, and it is read once more at its exit; each program runs from a `cat` copy of its binary with address randomization off, the median of five runs, every language on 2026-12-01 (the others' binaries those of 2026-11-14). The kernel counts a process's resident pages per CPU and adds each CPU's count to the total only in batches of 64 pages (256 KB), and `ru_maxrss` is read from that total, so it reads below the true peak, by about 150 to 950 KB on most single-threaded tasks and by up to about 5 MB on the threaded `Matmul` tasks. The README's summary gives `ru_maxrss` only, for every language; the exact peak is given here beside it. Go's exact column is read with the reader keeping each thread's `statm` file open, so a reading costs little and Go's two LZW tasks, whose runtime returns memory through tens of thousands of such calls, read close to their unmeasured runs; `Compress::LZWDecode`'s peak also moves with the machine's load (22.1 to 36.4 MB here, median 22.8 MB), so its median of five is read with that in mind.

| Language | 50 tasks (s) | Average peak memory (`ru_maxrss`) | Average peak memory (exact) | time × Avant | peak memory × Avant (`ru_maxrss`) | peak memory × Avant (exact) | time, geometric mean × Avant |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Avant | **85.107** | 26.7 MB | 27.1 MB | 1.00× | 1.00× | 1.00× | 1.00× |
| C (Clang) | 138.008 | **23.0 MB** | 23.2 MB | 1.62× | 0.86× | 0.86× | 1.69× |
| C (GCC) | 143.231 | 23.0 MB | **23.1 MB** | 1.68× | 0.86× | 0.85× | 1.76× |
| Rust | 137.709 | 29.3 MB | 29.6 MB | 1.62× | 1.10× | 1.09× | 1.72× |
| Crystal | 194.527 | 65.2 MB | 65.6 MB | 2.29× | 2.44× | 2.42× | 2.60× |
| Go | 311.401 | 62.8 MB | 65.4 MB | 3.66× | 2.35× | 2.41× | 3.17× |

The geometric-mean column is the mean over the 50 tasks of each task's time over Avant's, so every task weighs alike; the total is dominated by the longest tasks.

**Against release 0.52.0, in the same session and by the same method** (0.52.0's source built here, which builds its published compiler byte for byte; both on the same task sources): 0.99× the time (the geometric mean over the 50 tasks, within its spread; their total 85.5 s to 85.1 s) at the same average peak memory (`ru_maxrss` 26.7 MB both, exact 27.2 MB to 27.1 MB). This release is about correctness and changed no hot path on purpose. The largest changes: `Template::Regex` 0.84× (std.regex's literal-pattern scanner, corrected for its wrong answers, checks a pattern's shape and does less work on this task's patterns); `Calculator::Ast` 1.05×, slower beyond its spread at the same instruction count (where its code lands, not what it runs); `Matmul::T4` 0.92× its memory and `Matmul::T16` 1.06× by `ru_maxrss` (the same instructions and threads; the task pool now hands a job to the worker that went idle last, which moves the threads' peaks; by the exact peak `Matmul::T16` reads 47.9 MB on both).

**Read the total task by task**: ten rows call a library (†), C's two A* rows are not the references' algorithm (‡), and two rows carry collection hints ([Reading these numbers](#reading-these-numbers)).

| Task | Avant | C | Rust | Crystal | Go |
| --- | ---: | ---: | ---: | ---: | ---: |
| `Binarytrees::Obj` | **1.092** | 6.487 | 6.849 | 2.925 | 6.155 |
| `Binarytrees::Arena` | 0.985 | 1.039 | **0.908** | 1.653 | 0.953 |
| `Brainfuck::Array` | **2.167** | 3.455 | 4.066 | 7.098 | 3.837 |
| `Brainfuck::Recursion` | **4.368** | 4.721 | 5.276 | 4.689 | 5.132 |
| `Matmul::Single` | **2.097** | 11.101 | 11.558 | 11.829 | 12.492 |
| `Matmul::T4` | **0.733** | 2.924 | 3.015 | 4.757 | 7.838 |
| `Matmul::T8` | **0.544** | 1.587 | 1.644 | 4.544 | 4.070 |
| `Matmul::T16` | **0.519** | 0.830 | 1.065 | 3.608 | 2.139 |
| `Base64::Encode` † | **0.447** | 0.497 | 1.041 | 3.490 | 5.941 |
| `Base64::Decode` † | **0.517** | 0.573 | 0.977 | 3.351 | 3.958 |
| `Json::Generate` | 0.810 | 1.554 | **0.670** | 2.979 | 3.592 |
| `Json::ParseDom` † | 0.305 | **0.292** | 4.273 | 1.710 | 5.128 |
| `Json::ParseMapping` † | 0.797 | **0.746** | 1.157 | 4.371 | 8.027 |
| `CSV::Parse` | **1.597** | 6.257 | 2.789 | 9.475 | 8.802 |
| `Etc::Sieve` | 2.664 | **1.893** | 1.916 | 4.490 | 3.792 |
| `Etc::TextRaytracer` | **2.336** | 3.250 | 2.538 | 3.525 | 4.135 |
| `Etc::NeuralNet` | 2.756 | **2.654** | 2.967 | 3.137 | 4.717 |
| `Etc::CacheSimulation` | **1.248** | 2.243 | 2.077 | 4.198 | 5.057 |
| `Etc::GameOfLife` | **2.425** | 3.577 | 3.606 | 6.274 | 2.488 |
| `Etc::Words` | **1.500** | 4.621 | 2.481 | 2.300 | 2.949 |
| `Etc::LogParser` † | 1.171 | 1.345 | **0.864** | 2.942 | 79.266 |
| `Template::Regex` † | **1.340** | 3.200 | 8.642 | 4.342 | 21.198 |
| `Template::Parse` | **1.092** | 2.479 | 2.802 | 6.547 | 2.551 |
| `Sort::Quick` | 2.759 | 2.651 | **2.640** | 3.635 | 2.915 |
| `Sort::Merge` | 3.297 | **2.394** | 3.303 | 5.566 | 3.589 |
| `Sort::Self` | **0.571** | 4.487 | 1.544 | 2.453 | 3.063 |
| `Graph::BFS` | 3.274 | **2.425** | 2.895 | 4.292 | 5.223 |
| `Graph::DFS` | 2.852 | **2.133** | 2.531 | 3.782 | 3.300 |
| `Graph::AStar` | **3.075** | 5.225 ‡ | 5.525 | 4.678 | 10.289 |
| `Hash::SHA256` | **0.519** | 2.246 | 2.144 | 2.263 | 2.559 |
| `Hash::CRC32` † | **0.032** | 1.943 | 1.950 | 1.940 | 9.272 |
| `Calculator::Ast` | **0.716** | 2.739 | 1.639 | 1.333 | 2.132 |
| `Calculator::Interpreter` | **1.589** | 2.830 | 2.167 | 2.102 | 1.799 |
| `Maze::Generator` | **1.152** | 1.226 | 2.027 | 5.454 | 3.396 |
| `Maze::BFS` | 1.356 | **1.317** | 2.117 | 6.553 | 4.350 |
| `Maze::AStar` | **1.907** | 3.557 ‡ | 2.590 | 7.896 | 7.585 |
| `CLBG::Fannkuchredux` | **2.144** | 2.680 | 2.398 | 2.455 | 2.598 |
| `CLBG::Mandelbrot` | 2.249 | 2.188 | 2.304 | 2.251 | **2.178** |
| `CLBG::Nbody` | 3.510 | 3.516 | **3.280** | 3.566 | 4.008 |
| `CLBG::Spectralnorm` | **1.990** | 2.724 | 2.729 | 2.874 | 2.712 |
| `Compress::BWTEncode` † | 1.282 | 1.717 | **0.979** | 3.335 | 4.607 |
| `Compress::BWTDecode` † | **3.615** | 3.691 | 4.109 | 4.159 | 6.540 |
| `Compress::HuffEncode` | 1.931 | 1.943 | **1.605** | 2.468 | 2.520 |
| `Compress::HuffDecode` | 1.294 | **1.037** | 1.576 | 2.481 | 3.471 |
| `Compress::ArithEncode` | 2.766 | 2.679 | **2.633** | 3.306 | 2.871 |
| `Compress::ArithDecode` | 2.371 | **2.330** | 3.327 | 2.574 | 2.554 |
| `Compress::LZWEncode` | **1.490** | 3.278 | 1.616 | 2.475 | 3.937 |
| `Compress::LZWDecode` † | **0.570** | 1.489 | 1.601 | 1.787 | 5.814 |
| `Distance::Jaro` | 2.105 | **2.020** | 2.090 | 2.837 | 2.047 |
| `Distance::NGram` | **1.181** | 4.216 | 1.210 | 1.779 | 1.856 |

† 10 of the 50 rows rely on a library or on the runtime's C, as an Avant program written for the task would: `Hash::CRC32` on [std.digest](README.md#stddigest) (Chromium's carry-less-multiply CRC-32, vendored C), `Base64::Encode` and `Decode` on [std.base64](README.md#stdbase64) (aklomp/base64, vendored C), `Json::ParseDom` and `ParseMapping` on [std.json](README.md#stdjson) (yyjson), `Template::Regex` and `Etc::LogParser` on [std.regex](README.md#stdregex) (PCRE2 and re2c), `Compress::BWTEncode` and `BWTDecode` on the runtime's C Burrows-Wheeler transform and inverse, `Compress::LZWDecode` on the runtime's C buffer copies.

## Where Avant loses

Avant is the fastest of these five on 30 of 50 tasks. Against the best of *every* language measured on this machine (C under both GCC and Clang included): at or ahead on 30 tasks, the median task 0.97× the best, no task more than 1.5× behind. The worst by time:

| Task | Avant (s) | Best (s) | Behind by |
| --- | ---: | ---: | ---: |
| `Etc::Sieve` | 2.664 | 1.893 (C, Clang) | 1.41× |
| `Sort::Merge` | 3.297 | 2.394 (C, Clang) | 1.38× |
| `Etc::LogParser` | 1.171 | 0.864 (Rust) | 1.36× |
| `Graph::DFS` | 2.852 | 2.106 (C, GCC) | 1.35× |
| `Graph::BFS` | 3.274 | 2.425 (C, Clang) | 1.35× |
| `Compress::BWTEncode` | 1.282 | 0.979 (Rust) | 1.31× |
| `Compress::HuffDecode` | 1.294 | 1.037 (C, Clang) | 1.25× |
| `Json::Generate` | 0.810 | 0.670 (Rust) | 1.21× |

By peak memory (`ru_maxrss`): at or below the best on 12 tasks, the median task at 1.25×, 8 tasks more than 1.5× above; by the exact peak: at or below the best on 13, the median task at 1.22×, 8 more than 1.5× above. The worst:

| Task | Avant (MB, `ru_maxrss`) | Best (MB) | Above by | Avant (MB, exact) | Best (MB, exact) | Above by |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Compress::LZWEncode` | 10.7 | 3.4 (C, Clang) | 3.15× | 11.1 | 3.4 (C, GCC) | 3.24× |
| `Etc::CacheSimulation` | 6.4 | 3.1 (C, Clang) | 2.04× | 6.6 | 3.4 (C, GCC) | 1.96× |
| `Matmul::T8` | 46.3 | 27.6 (C, GCC) | 1.68× | 48.1 | 27.8 (C, GCC) | 1.73× |
| `Matmul::T16` | 44.9 | 27.6 (C, Clang) | 1.62× | 47.9 | 27.9 (C, GCC) | 1.72× |
| `Matmul::Single` | 43.2 | 27.4 (C, Clang) | 1.57× | 43.6 | 27.6 (C, GCC) | 1.58× |
| `Etc::GameOfLife` | 46.4 | 29.5 (Go) | 1.57× | 46.7 | 31.4 (C, GCC) | 1.49× |

Most of the small tasks allocate in every run, as their references do; a small program's young generation starts at 1 MiB and grows only when the program needs it, so they read about 3.5 MB where the references read 2 to 4 MB.

Crystal and Go are compiled and garbage-collected too, so trailing either on any task, in time or memory, is a defect. Avant trails on 8:

| Task | Behind |
| --- | --- |
| `Binarytrees::Arena` | time 1.03× Go |
| `Matmul::Single` | memory 1.12× Crystal |
| `Etc::GameOfLife` | memory 1.57× Go |
| `Calculator::Interpreter` | memory 1.04× Go |
| `CLBG::Mandelbrot` | time 1.03× Go |
| `Compress::BWTDecode` | memory 1.08× Crystal |
| `Compress::LZWEncode` | memory 1.12× Crystal, 1.08× Go |
| `Distance::Jaro` | time 1.03× Go |

The memory rows are by `ru_maxrss`; by the exact peak three of them are above Crystal's (`Matmul::Single` 1.11×, `Compress::BWTDecode` 1.06×, `Compress::LZWEncode` 1.02×) and two above Go's (`Etc::GameOfLife` 1.49×, `Compress::LZWEncode` 1.06×).

Avant's numbers are the median of five rounds, the others' one run: ratios within a few percent may be noise.

The tables understate allocation-heavy code: the two rows that would be worse are fast because they are hinted ([What allocation costs today](README.md#what-allocation-costs-today)).

## HTTP and WebSocket servers

The most basic server in each language: `GET /` answered with `hello` over keep-alive connections, each an optimized build, all eight in one session on the LangArena server (AMD EPYC 7351P, boost off at 2.4 GHz), 2026-12-01, Avant release 0.53.0. Each row is the median of three runs, each run a fresh server, one checked request, a 2-second warm-up and the measured load, the order of the rows rotating; every server passed the same correctness checks first (pipelined and split requests, a client that closes without reading). Sources and script: `bench/http/`.

| Server | No pipelining (requests per second) | Peak memory | 16 pipelined (requests per second) | Peak memory |
| --- | ---: | ---: | ---: | ---: |
| Avant (`std.http`) | 352,041 | 3.9 MB | **4,175,997** | 4.2 MB |
| C (h2o) | 340,304 | 9.5 MB | 1,598,348 | 10.5 MB |
| Rust (std, thread per connection) | 342,027 | 6.5 MB | 1,745,331 | 19.8 MB |
| Rust (hyper) | **352,558** | 12.6 MB | 3,937,712 | 28.1 MB |
| Go (`net/http`) | 184,571 | 30.0 MB | 426,289 | 84.4 MB |
| Go (fasthttp) | 342,718 | 17.7 MB | 3,439,121 | 28.4 MB |
| Crystal (`HTTP::Server`) | 163,578 | 34.8 MB | 309,055 | 105.6 MB |
| Valk (`http.serve_fast`) | 320,604 | 23.0 MB | 3,775,350 | 83.1 MB |

**Method.** No pipelining: `wrk -t8 -c256 -d10s --latency`. Pipelined: `wrk -t8 -c900 -d5 --timeout 8 -s pipe.lua -- 16`, 900 connections with 16 requests in every write, as Valk's published benchmark. The load generator runs on the same machine, and the servers use their default thread counts.

**The first column is not a ranking**: `wrk`'s eight threads use 7.5 to 8 of their 8 cores for every row from 320,000 requests a second up, so it shows that none of those six servers is the limit at 256 connections, and what each costs in memory. Pipelined, Avant answers the most requests at the least memory. hyper and fasthttp also send a `Date` header (121 and 139 bytes an answer against Avant's 84), Valk does not.

The WebSocket echo, in the same session: messages per second over 8 connections for 10 seconds, the median of three runs. The echo has two speeds from run to run on this machine (about 72,000 and 83,000 messages a second; h2o's three runs here read 72,160 to 88,179), so five more runs right after, each alternating with release 0.52.0's server, compare the two: Avant at 82,590 (0.52.0's 75,705, slower in four of the five rounds) and h2o at 82,670.

| Server | Messages per second | Peak memory |
| --- | ---: | ---: |
| Avant (`std.http`) | 82,098 | 4.7 MB |
| C (h2o) | 78,634 | 9.1 MB |
| Rust (std, thread per connection) | **89,494** | 2.6 MB |
| Go (`net/http`) | 53,767 | 11.3 MB |
| Crystal (`HTTP::Server`) | 64,170 | 11.3 MB |

## Reading these numbers

These notes are about [LangArena](#langarena).

- **Build flags.** Avant: `--release --cpu=v3` (x86-64-v3). C and C++: LangArena's `-O3 -march=native -mtune=native` (Zen 1 here, a superset of v3); the C column is Clang, the faster of the two C compilers (GCC: 143.231 s, 23.0 MB). Rust (`cargo build --release`), Go and Crystal (`--release`): their defaults.
- **The whole process is timed**: start-up, data preparation, warm-up and the timed iterations; LangArena's published numbers count only the timed iterations.
- **Compiled-in task sizes.** Avant compiles the task configuration in as constants, the others read `run.js` at run time, so LLVM can specialize Avant's loops on the sizes.
- **Rows that are not comparable programs.** Avant's tasks now do what their references do (above): each `Matmul` task sums every dot product with one accumulator and stores the whole result matrix, `Compress::LZWEncode` keys its dictionary by the byte sequence, built afresh in every run, `LZWDecode`'s decoder finds each entry by its code, as C's does (an offset and a length where C keeps a pointer and a length), `Hash::SHA256` is written in Avant as its references write it (its "SHA-256" is their eight-chain hash, not FIPS SHA-256, so no library computes it), and `Hash::CRC32` calls std.digest, as an Avant program would (†). **C's two A\* rows** (‡, `Graph::AStar` and `Maze::AStar`, under both C compilers) are not the references' algorithm: C's priority-queue pop compares the root's children with the minimum it has just taken off, which neither is below, so it never sifts down and leaves the last item at the root, and its open set is not kept in cost order; these rows are left out of any comparison of the A\* tasks.
- **Rows on a library** (the † rows: the library's speed, through Avant's bindings): every release also measures a pure-Avant twin of each, the references' algorithm written in Avant (`Hash::CRC32`'s bitwise loop, `Base64::Encode` and `Decode` as Go's encoding/base64, the JSON parse as serde_json's one-pass recursive descent, the regex tasks on Go's regexp (its parser, compiler, backtracker and Pike VM), the BWT inverse and LZW decode as the C reference writes them), and its record gives the totals twice, as written and in Avant alone. Where the references' algorithms differ, a row has two twins: the common one, the majority's algorithm, counts in the pure total, and the clever one, the approach of the reference ranked first on the task in LangArena's results, in a second line beside it. `Compress::BWTEncode`'s twin sorts each doubling round by comparison, as Rust (ranked first) and Go do, with C's two counting sorts measured beside; `Etc::CacheSimulation`'s makes a node at every miss, as C (ranked first) and Go do, where the task keeps Rust's node array; `Json::ParseMapping`'s clever twin parses the whole document and reads x, y and z from it, as C (ranked first) does, and its common twin decodes into types as Rust and Go do. `Compress::LZWEncode`'s clever twin keeps its phrase in one growing buffer looked up in place, making a key only at a miss, as Rust (ranked first) does; the task itself builds a new string at every byte, as C and Go do.
- **Rows that carry collection hints.** `Binarytrees::Obj` and `Calculator::Ast` call `gc.hold` and `gc.collect()` ([Collection hints](README.md#collection-hints)), telling the collector when not to run and when everything is dead; no reference has an equivalent. Unhinted, as measured with release 0.46.0 and the tasks' sources of then, `Binarytrees::Obj` took 2.882 s (Crystal, the table's fastest, 2.925 s) at 1.72× C's memory, and `Calculator::Ast` 1.541 s, 1.16× Crystal's time ([What allocation costs today](README.md#what-allocation-costs-today)).
- **What the references call**: `Json::ParseDom` and `ParseMapping` (yyjson in Avant and C, simdjson in C++, serde in Rust), `Base64::Encode` and `Decode` (the aklomp codec in Avant and C), `Template::Regex` and `Etc::LogParser` (PCRE2 in Avant and C, RE2 in C++, the `regex` crate in Rust). `Sort::Self` is each language's library sort, by the task's definition. In `CSV::Parse` Rust and C++ use CSV libraries; in `Json::Generate` C and C++ use JSON libraries, Avant its own buffer.
- **Scope.** All 50 tasks; `Etc::TextRaytracer` times its whole render.
- **Equivalent programs is the rule**: Avant's tasks follow the C and Rust references' algorithms and data widths; a row that does not is named above until rewritten.

## Garbage collector

Valk's garbage-collector benchmark suite, from [Valk](https://github.com/valk-lang/valk) 0.8.5 (`examples/bench/gc`, where it exists for Valk, Go, D and C#), with Avant, Crystal and Java ports; the programs, the runner and the full method are in `bench/valk-gc/` (its README). Seven scenarios, each isolating one cost of a collector, run in one process in upstream's order; each program prints each scenario's own time (`time_us`), and peak memory is GNU `time`'s `%M` of the process. One unmeasured warm-up round, then seven rounds; in each round every row runs once as a fresh process, the order rotating; every run's verification values checked. Measured on 2026-12-01 on the whole machine, Avant release 0.53.0's compiler:

```
date: 2026-12-01T17:46:18Z
kernel: Linux 7.3.4-zabbly+
cpu: AMD EPYC 7351P 16-Core Processor (32 threads)
governor: performance x32
memory: 128789 MB total, 125483 MB available
avant: release 0.53.0 (avant-c-release, sha256 18f7ac9bce405189)
valk: valk-0.8.5
go: go version go1.26.0 linux/amd64 GOAMD64=v1
ldc2: LDC - the LLVM D compiler (1.41.0):   based on DMD v2.111.0 and LLVM 19.1.7 
dotnet: SDK 10.0.115, runtime 10.0.15
crystal: Crystal 1.21.1 [73ea5c2b1] (2026-09-26), LLVM 20.1.8
java: openjdk version "25.0.5.0.3" 2026-10-24
perf: perf version 7.0.14
rounds: 7 (after one unmeasured warm-up round), 84 processes a round, rotating order
sets: headline variants iso
```

| # | Scenario | What the program does |
| --- | --- | --- |
| 1 | short-lived | 10,000,000 nodes, each stored into a sink (only the last stays live) |
| 2 | stable collects | a 500,000-node list; then 500 × (one allocation, one forced collection) |
| 3 | build chain | a 5,000,000-node list |
| 4 | free chain | drops that list, then four forced collections |
| 5 | mutate links | a 200,000-node list; 50 × "move the head to the tail" |
| 6 | churn + live | a 500,000-node live list; 5,000,000 sink allocations; one forced collection |
| 7 | tree churn | 400 × build a depth-14 binary tree, count it, drop it; one forced collection |
| 8 | reverse live links | added by Avant, not part of Valk's suite, only in the scenario-isolated builds |

**What the tables do not settle** (the suite's README has every note): a node is 8 bytes in Go, 24 in C# and a 24-byte class instance in D, 16 in the others, so the same number of nodes is not the same bytes; scenario 4's timed region includes returning memory to the system in Go and D only; Valk's compiler puts scenario 7's trees in a region, so they never reach its collector (the `--no-regions` variant below); C# and Java compile while they run, and Java sizes its heap from the machine's memory; each program's forced collection is its language's own (Valk's is a local collection, proportional to what changed).

**Table 1.** The seven scenarios in one process: `time_us` of each scenario, in ms, median (minimum–maximum) of 7 runs, and the process's peak RSS

| Row | 1 short-lived | 2 stable collects | 3 build chain | 4 free chain | 5 mutate links | 6 churn + live | 7 tree churn | Peak RSS, MB (the process) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Avant `--release` (x86-64-v2, the compiler's default) | 38.5 (38.3–39.7) | 5.12 (5.10–5.19) | 186 (183–229) | 0.460 (0.440–0.590) | 16.9 (16.9–17.0) | 34.5 (33.9–34.7) | 154 (154–156) | 85.8 (85.8–85.9) |
| Avant `--release --cpu=v3` | 39.7 (38.3–39.9) | 5.13 (5.12–5.17) | 185 (182–188) | 0.447 (0.444–0.488) | 16.9 (16.9–17.0) | 34.5 (34.4–36.9) | 154 (154–160) | 85.8 (85.8–85.9) |
| Valk 0.8.5 `--release` | 40.9 (40.4–41.3) | 0.815 (0.768–0.862) | 174 (172–177) | 84.9 (83.1–89.3) | 21.1 (21.0–21.2) | 19.8 (19.7–20.8) | 129 (109–138) | 81.1 (81.1–81.2) |
| Go | 373 (370–374) | 16868 (16697–17069) | 277 (272–282) | 16.4 (14.8–281) | 16.9 (16.8–17.0) | 318 (314–329) | 813 (801–835) | 44.2 (43.4–44.7) |
| D (LDC `-O3 -release -boundscheck=off`) | 452 (449–458) | 5158 (5110–5223) | 459 (455–469) | 28.6 (28.1–31.5) | 24.1 (23.4–24.5) | 303 (302–337) | 793 (790–798) | 161.0 (160.7–161.2) |
| C# (.NET, tiered JIT) | 226 (222–229) | 9411 (9242–9437) | 591 (589–599) | 74.5 (72.6–76.6) | 32.7 (32.3–33.1) | 125 (124–127) | 413 (408–416) | 156.7 (156.4–157.0) |
| Crystal `--release` (new port) | 335 (327–353) | 3759 (3733–4257) | 330 (327–338) | 6.54 (6.26–39.6) | 26.2 (25.6–28.8) | 107 (102–119) | 285 (283–295) | 185.7 (185.2–186.0) |
| Java (G1, new port) | 150 (147–151) | 16030 (15748–16785) | 446 (381–539) | 20.5 (19.7–21.8) | 25.6 (25.0–26.1) | 123 (119–136) | 228 (223–231) | 254.0 (253.2–254.7) |

**Table 2.** Avant against Valk, scenario by scenario (Table 1's runs)

| Scenario | Avant row | Avant, ms | Valk, ms | Avant ÷ Valk (medians) | Verdict (all runs) |
| --- | --- | --- | --- | --- | --- |
| 1 short-lived | Avant `--release` | 38.5 (38.3–39.7) | 40.9 (40.4–41.3) | 0.94 | leads |
| 1 short-lived | Avant `--release --cpu=v3` | 39.7 (38.3–39.9) | 40.9 (40.4–41.3) | 0.97 | leads |
| 2 stable collects | Avant `--release` | 5.12 (5.10–5.19) | 0.815 (0.768–0.862) | 6.29 | trails |
| 2 stable collects | Avant `--release --cpu=v3` | 5.13 (5.12–5.17) | 0.815 (0.768–0.862) | 6.30 | trails |
| 3 build chain | Avant `--release` | 186 (183–229) | 174 (172–177) | 1.07 | trails |
| 3 build chain | Avant `--release --cpu=v3` | 185 (182–188) | 174 (172–177) | 1.06 | trails |
| 4 free chain | Avant `--release` | 0.460 (0.440–0.590) | 84.9 (83.1–89.3) | 0.01 | leads |
| 4 free chain | Avant `--release --cpu=v3` | 0.447 (0.444–0.488) | 84.9 (83.1–89.3) | 0.01 | leads |
| 5 mutate links | Avant `--release` | 16.9 (16.9–17.0) | 21.1 (21.0–21.2) | 0.80 | leads |
| 5 mutate links | Avant `--release --cpu=v3` | 16.9 (16.9–17.0) | 21.1 (21.0–21.2) | 0.80 | leads |
| 6 churn + live | Avant `--release` | 34.5 (33.9–34.7) | 19.8 (19.7–20.8) | 1.75 | trails |
| 6 churn + live | Avant `--release --cpu=v3` | 34.5 (34.4–36.9) | 19.8 (19.7–20.8) | 1.75 | trails |
| 7 tree churn | Avant `--release` | 154 (154–156) | 129 (109–138) | 1.20 | trails |
| 7 tree churn | Avant `--release --cpu=v3` | 154 (154–160) | 129 (109–138) | 1.20 | trails |

Peak RSS beside these times (one process runs the seven scenarios, so it has one peak; Table 1's runs, medians): Avant `--release` 85.8 MB (÷ Valk 1.06); Avant `--release --cpu=v3` 85.8 MB (÷ Valk 1.06); Valk 81.1 MB. Per scenario: Table 10.

A verdict is `leads` when Avant's slowest run is faster than Valk's fastest, `trails` when Avant's fastest is slower than Valk's slowest, `ranges overlap` otherwise.

**Table 3.** The labelled variants: `time_us` of each scenario, in ms, median (minimum–maximum), and the process's peak RSS; each variant under the row it is read against

| Row | 1 short-lived | 2 stable collects | 3 build chain | 4 free chain | 5 mutate links | 6 churn + live | 7 tree churn | Peak RSS, MB (the process) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Avant `--release` (x86-64-v2, the compiler's default) | 38.5 (38.3–39.7) | 5.12 (5.10–5.19) | 186 (183–229) | 0.460 (0.440–0.590) | 16.9 (16.9–17.0) | 34.5 (33.9–34.7) | 154 (154–156) | 85.8 (85.8–85.9) |
| Avant `--release --cpu=baseline` | 38.2 (38.1–39.9) | 5.12 (5.10–5.30) | 183 (181–186) | 0.452 (0.443–0.459) | 16.9 (16.9–17.1) | 34.5 (34.4–34.6) | 153 (153–161) | 85.9 (85.8–85.9) |
| Avant, young collections (not complete collections) | 38.4 (38.0–39.7) | 5.13 (5.11–5.22) | 183 (180–186) | 6.17 (6.14–6.35) | 16.9 (16.8–16.9) | 26.4 (26.2–26.6) | 159 (159–161) | 104.4 (104.3–104.4) |
| Avant `--release --cpu=v3` | 39.7 (38.3–39.9) | 5.13 (5.12–5.17) | 185 (182–188) | 0.447 (0.444–0.488) | 16.9 (16.9–17.0) | 34.5 (34.4–36.9) | 154 (154–160) | 85.8 (85.8–85.9) |
| Avant `--cpu=v3`, young collections (not complete) | 39.6 (38.3–39.9) | 5.17 (5.14–6.02) | 185 (182–189) | 6.14 (6.02–6.28) | 16.8 (16.8–17.0) | 26.5 (26.1–26.7) | 159 (159–219) | 104.4 (104.3–104.4) |
| Avant with hints (`gc.hold`, `gc.collect()`) | 38.4 (38.0–39.9) | 5.11 (5.10–5.14) | 269 (254–288) | 2.41 (2.40–2.44) | 17.0 (17.0–17.1) | 41.4 (41.3–41.6) | 134 (133–301) | 127.8 (127.8–127.8) |
| Avant `--cpu=v3` with hints | 38.5 (38.3–39.8) | 5.13 (5.09–5.16) | 279 (259–292) | 2.40 (2.39–2.42) | 17.0 (17.0–17.3) | 41.4 (41.1–44.2) | 133 (133–134) | 127.8 (127.8–128.1) |
| Valk 0.8.5 `--release` | 40.9 (40.4–41.3) | 0.815 (0.768–0.862) | 174 (172–177) | 84.9 (83.1–89.3) | 21.1 (21.0–21.2) | 19.8 (19.7–20.8) | 129 (109–138) | 81.1 (81.1–81.2) |
| Valk `--release --no-regions` | 41.2 (41.1–41.9) | 0.851 (0.750–0.904) | 171 (169–172) | 85.5 (83.9–85.8) | 21.1 (21.1–21.1) | 19.8 (19.1–21.1) | 217 (215–218) | 81.1 (81.1–81.1) |
| Go | 373 (370–374) | 16868 (16697–17069) | 277 (272–282) | 16.4 (14.8–281) | 16.9 (16.8–17.0) | 318 (314–329) | 813 (801–835) | 44.2 (43.4–44.7) |
| Go, plain sink (no atomic store) | 339 (337–341) | 16827 (16693–16858) | 271 (264–280) | 18.4 (14.7–331) | 16.9 (16.8–16.9) | 307 (304–328) | 803 (734–868) | 43.8 (42.9–45.1) |
| Go, `FreeOSMemory` outside scenario 4's timer | 370 (369–373) | 16750 (16621–16969) | 274 (268–284) | 9.89 (8.31–294) | 16.9 (16.9–17.0) | 321 (318–328) | 829 (746–865) | 43.6 (42.3–44.4) |
| Go, `GOGC=off` (upstream's README variant) | 367 (359–374) | 16794 (16705–16892) | 182 (173–183) | 17.7 (14.3–19.5) | 16.9 (16.8–16.9) | 224 (222–229) | 747 (734–767) | 224.9 (224.7–225.6) |
| D (LDC `-O3 -release -boundscheck=off`) | 452 (449–458) | 5158 (5110–5223) | 459 (455–469) | 28.6 (28.1–31.5) | 24.1 (23.4–24.5) | 303 (302–337) | 793 (790–798) | 161.0 (160.7–161.2) |
| D, `GC.minimize` outside scenario 4's timer | 453 (451–459) | 5163 (5134–5185) | 463 (459–466) | 3.73 (3.65–3.80) | 23.6 (22.7–23.9) | 302 (302–337) | 791 (790–794) | 161.0 (160.9–161.3) |
| C# (.NET, tiered JIT) | 226 (222–229) | 9411 (9242–9437) | 591 (589–599) | 74.5 (72.6–76.6) | 32.7 (32.3–33.1) | 125 (124–127) | 413 (408–416) | 156.7 (156.4–157.0) |
| C#, `DOTNET_TieredCompilation=0` | 184 (182–188) | 9397 (9270–9602) | 595 (592–597) | 72.0 (67.3–72.6) | 18.1 (17.9–18.2) | 106 (105–108) | 366 (362–368) | 151.5 (151.2–151.6) |
| Java (G1, new port) | 150 (147–151) | 16030 (15748–16785) | 446 (381–539) | 20.5 (19.7–21.8) | 25.6 (25.0–26.1) | 123 (119–136) | 228 (223–231) | 254.0 (253.2–254.7) |
| Java, `-XX:+UseParallelGC` | 201 (199–201) | 13492 (13458–13514) | 34.9 (31.9–35.3) | 10.6 (10.3–10.7) | 25.5 (25.0–25.6) | 65.9 (64.5–67.2) | 277 (276–293) | 365.7 (365.5–366.7) |

**Table 4.** Whole process (the seven scenarios): wall time and peak RSS, median (minimum–maximum)

| Row | Runs | Wall, s (shell clock around the launch) | Elapsed, s (GNU time `%e`) | Peak RSS, MB (GNU time `%M`) |
| --- | --- | --- | --- | --- |
| Avant `--release` (x86-64-v2, the compiler's default) | 7 | 0.518 (0.512–0.566) | 0.50 (0.49–0.55) | 85.8 (85.8–85.9) |
| Avant `--release --cpu=v3` | 7 | 0.516 (0.514–0.525) | 0.50 (0.50–0.51) | 85.8 (85.8–85.9) |
| Valk 0.8.5 `--release` | 7 | 0.556 (0.538–0.579) | 0.54 (0.52–0.56) | 81.1 (81.1–81.2) |
| Go | 7 | 19.004 (18.845–19.252) | 18.99 (18.83–19.23) | 44.2 (43.4–44.7) |
| D (LDC `-O3 -release -boundscheck=off`) | 7 | 7.405 (7.353–7.482) | 7.39 (7.33–7.46) | 161.0 (160.7–161.2) |
| C# (.NET, tiered JIT) | 7 | 11.136 (10.961–11.176) | 11.12 (10.94–11.16) | 156.7 (156.4–157.0) |
| Crystal `--release` (new port) | 7 | 5.080 (4.998–5.518) | 5.06 (4.98–5.50) | 185.7 (185.2–186.0) |
| Java (G1, new port) | 7 | 17.384 (16.997–18.086) | 17.37 (16.98–18.07) | 254.0 (253.2–254.7) |
| Avant `--release --cpu=baseline` | 7 | 0.511 (0.510–0.524) | 0.49 (0.49–0.51) | 85.9 (85.8–85.9) |
| Avant, young collections (not complete collections) | 7 | 0.557 (0.554–0.558) | 0.54 (0.54–0.54) | 104.4 (104.3–104.4) |
| Avant `--cpu=v3`, young collections (not complete) | 7 | 0.558 (0.556–0.618) | 0.54 (0.54–0.60) | 104.4 (104.3–104.4) |
| Avant with hints (`gc.hold`, `gc.collect()`) | 7 | 0.646 (0.624–0.814) | 0.62 (0.61–0.80) | 127.8 (127.8–127.8) |
| Avant `--cpu=v3` with hints | 7 | 0.646 (0.640–0.667) | 0.63 (0.61–0.64) | 127.8 (127.8–128.1) |
| Valk `--release --no-regions` | 7 | 0.644 (0.640–0.647) | 0.63 (0.62–0.63) | 81.1 (81.1–81.1) |
| Go, plain sink (no atomic store) | 7 | 18.998 (18.842–19.200) | 18.98 (18.82–19.18) | 43.8 (42.9–45.1) |
| Go, `FreeOSMemory` outside scenario 4's timer | 7 | 18.975 (18.767–19.201) | 18.96 (18.75–19.18) | 43.6 (42.3–44.4) |
| Go, `GOGC=off` (upstream's README variant) | 7 | 18.685 (18.617–18.791) | 18.67 (18.60–18.77) | 224.9 (224.7–225.6) |
| D, `GC.minimize` outside scenario 4's timer | 7 | 7.420 (7.390–7.456) | 7.40 (7.37–7.44) | 161.0 (160.9–161.3) |
| C#, `DOTNET_TieredCompilation=0` | 7 | 11.026 (10.899–11.233) | 11.01 (10.88–11.21) | 151.5 (151.2–151.6) |
| Java, `-XX:+UseParallelGC` | 7 | 14.402 (14.373–14.421) | 14.38 (14.35–14.40) | 365.7 (365.5–366.7) |

**Table 5.** Scenario-isolated builds, one scenario per process: `time_us`, in ms, median (minimum–maximum), and beside it the median peak RSS of the process that ran the scenario (its range in Table 6). Scenario 8 is added by Avant and is not part of Valk's suite

| Row | 1 short-lived | 2 stable collects | 3 build chain | 4 free chain | 5 mutate links | 6 churn + live | 7 tree churn | 8 reverse links (added) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Avant `--release` (x86-64-v2, the compiler's default) | 38.5 (37.7–40.5) · 3.4 MB | 1.18 (1.17–1.19) · 12.1 MB | 188 (185–237) · 85.4 MB | 0.484 (0.473–0.497) · 85.6 MB | 16.9 (16.8–17.8) · 5.9 MB | 27.1 (26.7–27.3) · 20.4 MB | 153 (153–153) · 6.6 MB | 23.3 (23.2–23.6) · 7.6 MB |
| Avant `--release --cpu=v3` | 39.0 (38.3–40.5) · 3.4 MB | 1.19 (1.18–1.22) · 12.1 MB | 188 (185–191) · 85.4 MB | 0.483 (0.473–0.507) · 85.6 MB | 16.9 (16.8–16.9) · 5.9 MB | 26.9 (26.5–30.2) · 20.4 MB | 155 (153–191) · 6.6 MB | 23.2 (23.2–23.5) · 7.6 MB |
| Valk 0.8.5 `--release` | 40.3 (39.9–40.6) · 4.2 MB | 1.03 (0.857–1.18) · 9.9 MB | 160 (160–163) · 80.9 MB | 84.8 (84.3–87.7) · 81.1 MB | 21.2 (21.1–21.3) · 5.2 MB | 20.7 (19.8–20.9) · 11.7 MB | 107 (101–126) · 2.9 MB | 315 (314–324) · 7.7 MB |
| Go | 373 (369–374) · 7.6 MB | 16898 (16621–16933) · 7.8 MB | 393 (387–412) · 43.1 MB | 96.5 (90.2–103) · 43.9 MB | 16.9 (16.8–16.9) · 4.6 MB | 460 (444–487) · 14.6 MB | 812 (741–844) · 8.5 MB | 21.6 (19.0–21.9) · 4.6 MB |
| D (LDC `-O3 -release -boundscheck=off`) | 455 (454–460) · 4.2 MB | 5108 (5041–5262) · 19.2 MB | 541 (538–543) · 159.2 MB | 29.8 (29.3–33.7) · 161.2 MB | 21.5 (21.2–24.5) · 9.7 MB | 336 (334–338) · 39.2 MB | 732 (724–747) · 8.4 MB | 26.6 (25.3–27.7) · 9.7 MB |
| C# (.NET, tiered JIT) | 223 (217–226) · 39.8 MB | 9141 (9050–9219) · 45.3 MB | 554 (552–557) · 151.3 MB | 40.8 (37.4–41.4) · 151.1 MB | 37.9 (37.6–38.3) · 43.9 MB | 151 (147–156) · 54.1 MB | 388 (374–393) · 38.5 MB | 70.5 (70.2–70.8) · 44.1 MB |
| Crystal `--release` (new port) | 347 (331–364) · 3.9 MB | 3735 (3714–4162) · 19.7 MB | 354 (350–358) · 168.2 MB | 314 (6.85–327) · 168.4 MB | 25.7 (25.0–28.6) · 9.4 MB | 178 (176–184) · 37.2 MB | 534 (527–567) · 4.4 MB | 28.7 (28.4–29.4) · 9.6 MB |
| Java (G1, new port) | 149 (148–155) · 176.9 MB | 16105 (15726–16883) · 100.8 MB | 102 (101–103) · 123.3 MB | 28.4 (26.9–30.3) · 156.3 MB | 26.1 (25.6–27.6) · 86.1 MB | 136 (135–137) · 115.6 MB | 355 (351–359) · 287.6 MB | 29.6 (29.3–34.9) · 85.8 MB |

**Table 6.** Scenario-isolated builds: peak RSS of the process that ran the scenario, MB, median (minimum–maximum). Scenario 4's process also ran scenario 3

| Row | 1 short-lived | 2 stable collects | 3 build chain | 4 free chain | 5 mutate links | 6 churn + live | 7 tree churn | 8 reverse links (added) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Avant `--release` (x86-64-v2, the compiler's default) | 3.4 (3.4–3.4) | 12.1 (12.1–12.2) | 85.4 (85.4–85.4) | 85.6 (85.6–85.7) | 5.9 (5.9–6.1) | 20.4 (20.4–20.6) | 6.6 (6.6–6.7) | 7.6 (7.6–7.8) |
| Avant `--release --cpu=v3` | 3.4 (3.4–3.4) | 12.1 (12.1–12.2) | 85.4 (85.4–85.4) | 85.6 (85.6–85.9) | 5.9 (5.8–5.9) | 20.4 (20.3–20.4) | 6.6 (6.6–6.8) | 7.6 (7.6–7.9) |
| Valk 0.8.5 `--release` | 4.2 (4.1–4.2) | 9.9 (9.9–9.9) | 80.9 (80.9–80.9) | 81.1 (81.1–81.2) | 5.2 (5.1–5.2) | 11.7 (11.6–11.7) | 2.9 (2.9–2.9) | 7.7 (7.7–7.7) |
| Go | 7.6 (7.3–7.8) | 7.8 (7.4–8.4) | 43.1 (42.6–43.6) | 43.9 (43.6–44.4) | 4.6 (4.4–4.9) | 14.6 (14.4–15.1) | 8.5 (8.1–9.4) | 4.6 (4.4–4.6) |
| D (LDC `-O3 -release -boundscheck=off`) | 4.2 (4.1–4.2) | 19.2 (18.9–19.2) | 159.2 (159.0–159.2) | 161.2 (160.7–161.3) | 9.7 (9.5–9.7) | 39.2 (38.9–39.4) | 8.4 (8.4–8.5) | 9.7 (9.5–9.7) |
| C# (.NET, tiered JIT) | 39.8 (39.8–40.0) | 45.3 (45.1–45.6) | 151.3 (150.9–151.4) | 151.1 (151.0–151.3) | 43.9 (43.6–43.9) | 54.1 (54.1–54.2) | 38.5 (38.2–38.9) | 44.1 (43.8–44.3) |
| Crystal `--release` (new port) | 3.9 (3.7–4.0) | 19.7 (19.1–19.7) | 168.2 (167.7–168.6) | 168.4 (167.9–168.6) | 9.4 (9.2–9.7) | 37.2 (37.2–37.5) | 4.4 (4.2–4.5) | 9.6 (9.4–9.7) |
| Java (G1, new port) | 176.9 (176.8–177.1) | 100.8 (100.4–101.4) | 123.3 (122.8–123.5) | 156.3 (156.0–156.6) | 86.1 (85.2–86.5) | 115.6 (114.8–115.9) | 287.6 (287.5–287.8) | 85.8 (85.4–86.1) |

**Table 10.** The scoreboard, isolated (Table 5's runs): Avant against Valk and Go, time and peak RSS per scenario

| Scenario | Avant, ms | Avant, MB | Valk, ms | Valk, MB | Go, ms | Go, MB | ÷ Valk, time | ÷ Valk, memory | against Valk (all runs) | ÷ Go, time | ÷ Go, memory | against Go (all runs) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1 short-lived | 38.5 (37.7–40.5) | 3.4 (3.4–3.4) | 40.3 (39.9–40.6) | 4.2 (4.1–4.2) | 373 (369–374) | 7.6 (7.3–7.8) | 0.96 | 0.81 | ranges overlap | 0.10 | 0.45 | leads |
| 2 stable collects | 1.18 (1.17–1.19) | 12.1 (12.1–12.2) | 1.03 (0.857–1.18) | 9.9 (9.9–9.9) | 16898 (16621–16933) | 7.8 (7.4–8.4) | 1.14 | 1.23 | ranges overlap | 0.00 | 1.55 | leads |
| 3 build chain | 188 (185–237) | 85.4 (85.4–85.4) | 160 (160–163) | 80.9 (80.9–80.9) | 393 (387–412) | 43.1 (42.6–43.6) | 1.17 | 1.06 | trails | 0.48 | 1.98 | leads |
| 4 free chain | 0.484 (0.473–0.497) | 85.6 (85.6–85.7) | 84.8 (84.3–87.7) | 81.1 (81.1–81.2) | 96.5 (90.2–103) | 43.9 (43.6–44.4) | 0.01 | 1.06 | leads | 0.01 | 1.95 | leads |
| 5 mutate links | 16.9 (16.8–17.8) | 5.9 (5.9–6.1) | 21.2 (21.1–21.3) | 5.2 (5.1–5.2) | 16.9 (16.8–16.9) | 4.6 (4.4–4.9) | 0.80 | 1.14 | leads | 1.00 | 1.28 | ranges overlap |
| 6 churn + live | 27.1 (26.7–27.3) | 20.4 (20.4–20.6) | 20.7 (19.8–20.9) | 11.7 (11.6–11.7) | 460 (444–487) | 14.6 (14.4–15.1) | 1.31 | 1.75 | trails | 0.06 | 1.40 | leads |
| 7 tree churn | 153 (153–153) | 6.6 (6.6–6.7) | 107 (101–126) | 2.9 (2.9–2.9) | 812 (741–844) | 8.5 (8.1–9.4) | 1.44 | 2.32 | trails | 0.19 | 0.78 | leads |
| 8 reverse links (added) | 23.3 (23.2–23.6) | 7.6 (7.6–7.8) | 315 (314–324) | 7.7 (7.7–7.7) | 21.6 (19.0–21.9) | 4.6 (4.4–4.6) | 0.07 | 0.99 | leads | 1.08 | 1.66 | trails |

Avant is the `--release` row. Memory is the peak RSS of the process that ran the scenario (scenario 4's also ran 3). The verdicts are Table 2's, on time.
