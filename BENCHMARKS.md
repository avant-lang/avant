# Avant benchmarks

The full measurements behind the four tables of the README's [Benchmarks](README.md#benchmarks) section: how each number was taken, the per-task tables, where Avant loses, the peak memory read two ways, and the notes needed before quoting any of them.

## Contents

- [LangArena](#langarena)
- [Where Avant loses](#where-avant-loses)
- [HTTP and WebSocket servers](#http-and-websocket-servers)
- [Reading these numbers](#reading-these-numbers)
- [Garbage collector](#garbage-collector)
- [Standard library (SQLite and TLS)](#standard-library-sqlite-and-tls)

Each table names its machine and day (all on a server, AMD EPYC 7351P, with boost off). Every language is an optimized build; losses are printed as plainly as wins. Read [Reading these numbers](#reading-these-numbers) before quoting any.

## LangArena

[LangArena](https://github.com/kostya/LangArena) runs the same tasks in many languages. Seconds, lower is better; **bold** is the best of the five. Each task is one process: wall-clock time and peak memory (`ru_maxrss`, and the exact peak beside it, below), read by `/usr/bin/time` under LangArena's harness for the others, by a spawner without a wrapper's start-up for Avant. The server: AMD EPYC 7351P (Zen 1, 16 cores, 32 threads), boost off at a fixed 2.4 GHz, governor `performance`. Avant: 2026-12-02, release 0.53.0, `--release --cpu=v3`, the median of 5 rounds with the whole machine held and otherwise idle, each round with the task's code at another of five addresses (0, 16, 32, 48 and 448 bytes later: three of them move each loop within its 64-byte line, with innermost loops aligned to 16 bytes there, one moves the code by whole lines; the runtime's C code moves with the program's), so no single address decides a number; all 50 checksums correct; the others: 2026-11-14. Since release 0.52.0's tables every number is taken by the same method; the comparison below measures release 0.52.0 by the same method in the same session.

**The Avant build** is release 0.53.0 as users download it: the release job's build on Ubuntu 26.04, LLVM 22.1.8 for the compiler and its clang for the runtime, for the baseline x86-64. The numbers were measured with the same source built on this server with the same toolchain, which builds release 0.52.0's published compiler byte for byte.

**Peak memory, two ways.** `ru_maxrss` is the kernel's high-water mark of a process's resident memory, as every earlier table gave it (the others' from their 2026-11-14 runs, Avant's from the rounds of its times). The exact peak is the largest resident size the process reaches, read by `tools/la-run.c -p`: every system call that can lower the resident size waits until the process's resident size is read, and it is read once more at its exit; each program runs from a `cat` copy of its binary with address randomization off, the median of five runs, every language on 2026-12-02 (the others' binaries those of 2026-11-14). The kernel counts a process's resident pages per CPU and adds each CPU's count to the total only in batches of 64 pages (256 KB), and `ru_maxrss` is read from that total, so it reads below the true peak, by about 150 to 950 KB on most single-threaded tasks and by up to about 5 MB on the threaded `Matmul` tasks. The README's summary gives `ru_maxrss` only, for every language; the exact peak is given here beside it. Go's exact column is read with the reader keeping each thread's `statm` file open, so a reading costs little and Go's two LZW tasks, whose runtime returns memory through tens of thousands of such calls, read close to their unmeasured runs; `Compress::LZWDecode`'s peak also moves with the machine's load (22.4 to 29.0 MB here, median 25.2 MB), so its median of five is read with that in mind.

| Language | 50 tasks (s) | Average peak memory (`ru_maxrss`) | Average peak memory (exact) | time × Avant | peak memory × Avant (`ru_maxrss`) | peak memory × Avant (exact) | time, geometric mean × Avant |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Avant | **85.243** | 26.7 MB | 27.1 MB | 1.00× | 1.00× | 1.00× | 1.00× |
| C (Clang) | 138.008 | **23.0 MB** | 23.2 MB | 1.62× | 0.86× | 0.86× | 1.69× |
| C (GCC) | 143.231 | 23.0 MB | **23.1 MB** | 1.68× | 0.86× | 0.85× | 1.76× |
| Rust | 137.709 | 29.3 MB | 29.6 MB | 1.62× | 1.10× | 1.09× | 1.72× |
| Crystal | 194.527 | 65.2 MB | 65.5 MB | 2.28× | 2.44× | 2.42× | 2.60× |
| Go | 311.401 | 62.8 MB | 65.1 MB | 3.65× | 2.35× | 2.40× | 3.16× |

The geometric-mean column is the mean over the 50 tasks of each task's time over Avant's, so every task weighs alike; the total is dominated by the longest tasks.

**Against release 0.52.0, in the same session and by the same method** (0.52.0's source built here, which builds its published compiler byte for byte; both on the same task sources): 0.99× the time (the geometric mean over the 50 tasks, within its spread; their total 85.6 s to 85.2 s) at the same average peak memory (`ru_maxrss` 26.7 MB both, exact 27.2 MB to 27.1 MB). This release is about correctness and changed no hot path on purpose; no task is slower beyond its spread. The largest changes: `Template::Regex` 0.85× (std.regex's literal-pattern scanner, corrected for its wrong answers, checks a pattern's shape and does less work on this task's patterns); `Matmul::T4` 0.96× the time and 0.91× its memory, `Matmul::T16` 1.06× and `Matmul::T8` 1.03× their memory by `ru_maxrss` (the same instructions and the same 33 threads; the task pool now hands a job to the worker that went idle last, which moves the threads' peaks; by the exact peak all three are within their spread); `Base64::Encode` 1.03× its memory by `ru_maxrss` (4.1 MB to 4.2 MB: its exact peak grew by 44 KB, the runtime's larger code, which crosses one of the 256 KB batches in which the kernel counts `ru_maxrss`).

**Read the total task by task**: ten rows call a library (†), C's two A* rows are not the references' algorithm (‡), and two rows carry collection hints ([Reading these numbers](#reading-these-numbers)).

| Task | Avant | C | Rust | Crystal | Go |
| --- | ---: | ---: | ---: | ---: | ---: |
| `Binarytrees::Obj` | **1.097** | 6.487 | 6.849 | 2.925 | 6.155 |
| `Binarytrees::Arena` | 1.068 | 1.039 | **0.908** | 1.653 | 0.953 |
| `Brainfuck::Array` | **2.155** | 3.455 | 4.066 | 7.098 | 3.837 |
| `Brainfuck::Recursion` | **4.376** | 4.721 | 5.276 | 4.689 | 5.132 |
| `Matmul::Single` | **2.095** | 11.101 | 11.558 | 11.829 | 12.492 |
| `Matmul::T4` | **0.728** | 2.924 | 3.015 | 4.757 | 7.838 |
| `Matmul::T8` | **0.550** | 1.587 | 1.644 | 4.544 | 4.070 |
| `Matmul::T16` | **0.520** | 0.830 | 1.065 | 3.608 | 2.139 |
| `Base64::Encode` † | **0.448** | 0.497 | 1.041 | 3.490 | 5.941 |
| `Base64::Decode` † | **0.518** | 0.573 | 0.977 | 3.351 | 3.958 |
| `Json::Generate` | 0.807 | 1.554 | **0.670** | 2.979 | 3.592 |
| `Json::ParseDom` † | 0.301 | **0.292** | 4.273 | 1.710 | 5.128 |
| `Json::ParseMapping` † | 0.799 | **0.746** | 1.157 | 4.371 | 8.027 |
| `CSV::Parse` | **1.583** | 6.257 | 2.789 | 9.475 | 8.802 |
| `Etc::Sieve` | 2.666 | **1.893** | 1.916 | 4.490 | 3.792 |
| `Etc::TextRaytracer` | **2.338** | 3.250 | 2.538 | 3.525 | 4.135 |
| `Etc::NeuralNet` | 2.754 | **2.654** | 2.967 | 3.137 | 4.717 |
| `Etc::CacheSimulation` | **1.250** | 2.243 | 2.077 | 4.198 | 5.057 |
| `Etc::GameOfLife` | **2.421** | 3.577 | 3.606 | 6.274 | 2.488 |
| `Etc::Words` | **1.508** | 4.621 | 2.481 | 2.300 | 2.949 |
| `Etc::LogParser` † | 1.176 | 1.345 | **0.864** | 2.942 | 79.266 |
| `Template::Regex` † | **1.342** | 3.200 | 8.642 | 4.342 | 21.198 |
| `Template::Parse` | **1.101** | 2.479 | 2.802 | 6.547 | 2.551 |
| `Sort::Quick` | 2.757 | 2.651 | **2.640** | 3.635 | 2.915 |
| `Sort::Merge` | 3.300 | **2.394** | 3.303 | 5.566 | 3.589 |
| `Sort::Self` | **0.573** | 4.487 | 1.544 | 2.453 | 3.063 |
| `Graph::BFS` | 3.240 | **2.425** | 2.895 | 4.292 | 5.223 |
| `Graph::DFS` | 2.843 | **2.133** | 2.531 | 3.782 | 3.300 |
| `Graph::AStar` | **3.123** | 5.225 ‡ | 5.525 | 4.678 | 10.289 |
| `Hash::SHA256` | **0.519** | 2.246 | 2.144 | 2.263 | 2.559 |
| `Hash::CRC32` † | **0.032** | 1.943 | 1.950 | 1.940 | 9.272 |
| `Calculator::Ast` | **0.722** | 2.739 | 1.639 | 1.333 | 2.132 |
| `Calculator::Interpreter` | **1.563** | 2.830 | 2.167 | 2.102 | 1.799 |
| `Maze::Generator` | **1.150** | 1.226 | 2.027 | 5.454 | 3.396 |
| `Maze::BFS` | 1.362 | **1.317** | 2.117 | 6.553 | 4.350 |
| `Maze::AStar` | **1.906** | 3.557 ‡ | 2.590 | 7.896 | 7.585 |
| `CLBG::Fannkuchredux` | **2.142** | 2.680 | 2.398 | 2.455 | 2.598 |
| `CLBG::Mandelbrot` | 2.247 | 2.188 | 2.304 | 2.251 | **2.178** |
| `CLBG::Nbody` | 3.509 | 3.516 | **3.280** | 3.566 | 4.008 |
| `CLBG::Spectralnorm` | **1.986** | 2.724 | 2.729 | 2.874 | 2.712 |
| `Compress::BWTEncode` † | 1.300 | 1.717 | **0.979** | 3.335 | 4.607 |
| `Compress::BWTDecode` † | **3.636** | 3.691 | 4.109 | 4.159 | 6.540 |
| `Compress::HuffEncode` | 1.939 | 1.943 | **1.605** | 2.468 | 2.520 |
| `Compress::HuffDecode` | 1.289 | **1.037** | 1.576 | 2.481 | 3.471 |
| `Compress::ArithEncode` | 2.785 | 2.679 | **2.633** | 3.306 | 2.871 |
| `Compress::ArithDecode` | 2.394 | **2.330** | 3.327 | 2.574 | 2.554 |
| `Compress::LZWEncode` | **1.478** | 3.278 | 1.616 | 2.475 | 3.937 |
| `Compress::LZWDecode` † | **0.570** | 1.489 | 1.601 | 1.787 | 5.814 |
| `Distance::Jaro` | 2.098 | **2.020** | 2.090 | 2.837 | 2.047 |
| `Distance::NGram` | **1.177** | 4.216 | 1.210 | 1.779 | 1.856 |

† 10 of the 50 rows rely on a library or on the runtime's C, as an Avant program written for the task would: `Hash::CRC32` on [std.digest](README.md#stddigest) (Chromium's carry-less-multiply CRC-32, vendored C), `Base64::Encode` and `Decode` on [std.base64](README.md#stdbase64) (aklomp/base64, vendored C), `Json::ParseDom` and `ParseMapping` on [std.json](README.md#stdjson) (yyjson), `Template::Regex` and `Etc::LogParser` on [std.regex](README.md#stdregex) (PCRE2 and re2c), `Compress::BWTEncode` and `BWTDecode` on the runtime's C Burrows-Wheeler transform and inverse, `Compress::LZWDecode` on the runtime's C buffer copies.

## Where Avant loses

Avant is the fastest of these five on 30 of 50 tasks. Against the best of *every* language measured on this machine (C under both GCC and Clang included): at or ahead on 30 tasks, the median task 0.97× the best, no task more than 1.5× behind. The worst by time:

| Task | Avant (s) | Best (s) | Behind by |
| --- | ---: | ---: | ---: |
| `Etc::Sieve` | 2.666 | 1.893 (C, Clang) | 1.41× |
| `Sort::Merge` | 3.300 | 2.394 (C, Clang) | 1.38× |
| `Etc::LogParser` | 1.176 | 0.864 (Rust) | 1.36× |
| `Graph::DFS` | 2.843 | 2.106 (C, GCC) | 1.35× |
| `Graph::BFS` | 3.240 | 2.425 (C, Clang) | 1.34× |
| `Compress::BWTEncode` | 1.300 | 0.979 (Rust) | 1.33× |
| `Compress::HuffDecode` | 1.289 | 1.037 (C, Clang) | 1.24× |
| `Compress::HuffEncode` | 1.939 | 1.605 (Rust) | 1.21× |

By peak memory (`ru_maxrss`): at or below the best on 13 tasks, the median task at 1.25×, 8 tasks more than 1.5× above; by the exact peak: at or below the best on 13, the median task at 1.22×, 8 more than 1.5× above. The worst:

| Task | Avant (MB, `ru_maxrss`) | Best (MB) | Above by | Avant (MB, exact) | Best (MB, exact) | Above by |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Compress::LZWEncode` | 10.7 | 3.4 (C, Clang) | 3.15× | 11.1 | 3.4 (C, GCC) | 3.24× |
| `Etc::CacheSimulation` | 6.4 | 3.1 (C, Clang) | 2.04× | 6.6 | 3.4 (C, GCC) | 1.96× |
| `Matmul::T8` | 46.3 | 27.6 (C, GCC) | 1.68× | 48.0 | 27.8 (C, GCC) | 1.73× |
| `Matmul::T16` | 45.1 | 27.6 (C, Clang) | 1.63× | 48.1 | 27.9 (C, GCC) | 1.72× |
| `Matmul::Single` | 43.2 | 27.4 (C, Clang) | 1.58× | 43.6 | 27.6 (C, GCC) | 1.58× |
| `Etc::GameOfLife` | 46.4 | 29.5 (Go) | 1.57× | 46.7 | 31.4 (C, GCC) | 1.49× |

Most of the small tasks allocate in every run, as their references do; a small program's young generation starts at 1 MiB and grows only when the program needs it, so they read about 3.5 MB where the references read 2 to 4 MB.

Crystal and Go are compiled and garbage-collected too, so trailing either on any task, in time or memory, is a defect. Avant trails on 8:

| Task | Behind |
| --- | --- |
| `Binarytrees::Arena` | time 1.12× Go |
| `Matmul::Single` | memory 1.12× Crystal |
| `Etc::GameOfLife` | memory 1.57× Go |
| `Calculator::Interpreter` | memory 1.04× Go |
| `CLBG::Mandelbrot` | time 1.03× Go |
| `Compress::BWTDecode` | memory 1.08× Crystal |
| `Compress::LZWEncode` | memory 1.12× Crystal, 1.08× Go |
| `Distance::Jaro` | time 1.02× Go |

The memory rows are by `ru_maxrss`; by the exact peak three of them are above Crystal's (`Matmul::Single` 1.11×, `Compress::BWTDecode` 1.06×, `Compress::LZWEncode` 1.02×) and two above Go's (`Etc::GameOfLife` 1.47×, `Compress::LZWEncode` 1.02×).

Avant's numbers are the median of five rounds, the others' one run: ratios within a few percent may be noise.

The tables understate allocation-heavy code: the two rows that would be worse are fast because they are hinted ([What allocation costs today](README.md#what-allocation-costs-today)).

## HTTP and WebSocket servers

The most basic server in each language: `GET /` answered with `hello` over keep-alive connections, each an optimized build, all eight in one session on the LangArena server (AMD EPYC 7351P, boost off at 2.4 GHz), 2026-12-02, Avant release 0.53.0. Each row is the median of three runs, each run a fresh server, one checked request, a 2-second warm-up and the measured load, the order of the rows rotating; every server passed the same correctness checks first (pipelined and split requests, a client that closes without reading). Sources and script: `bench/http/`.

| Server | No pipelining (requests per second) | Peak memory | 16 pipelined (requests per second) | Peak memory |
| --- | ---: | ---: | ---: | ---: |
| Avant (`std.http`) | 352,118 | 3.9 MB | **4,111,515** | 4.2 MB |
| C (h2o) | 339,779 | 9.6 MB | 1,601,605 | 10.7 MB |
| Rust (std, thread per connection) | 345,557 | 7.0 MB | 1,730,916 | 19.1 MB |
| Rust (hyper) | **352,456** | 13.1 MB | 3,948,764 | 29.1 MB |
| Go (`net/http`) | 184,273 | 30.0 MB | 426,660 | 80.9 MB |
| Go (fasthttp) | 341,769 | 18.0 MB | 3,443,206 | 28.2 MB |
| Crystal (`HTTP::Server`) | 162,739 | 34.8 MB | 298,873 | 105.9 MB |
| Valk (`http.serve_fast`) | 320,905 | 23.0 MB | 3,800,142 | 83.2 MB |

**Method.** No pipelining: `wrk -t8 -c256 -d10s --latency`. Pipelined: `wrk -t8 -c900 -d5 --timeout 8 -s pipe.lua -- 16`, 900 connections with 16 requests in every write, as Valk's published benchmark. The load generator runs on the same machine, and the servers use their default thread counts.

**The first column is not a ranking**: `wrk`'s eight threads use 7.5 to 8 of their 8 cores for every row from 320,000 requests a second up, so it shows that none of those six servers is the limit at 256 connections, and what each costs in memory. Pipelined, Avant answers the most requests at the least memory. hyper and fasthttp also send a `Date` header (121 and 139 bytes an answer against Avant's 84), Valk does not.

The WebSocket echo, in the same session: messages per second over 8 connections for 10 seconds, the median of three runs. The echo has two speeds from run to run on this machine (about 72,000 and 83,000 messages a second; Avant's three runs here read 69,478 to 84,063 and h2o's 71,731 to 80,224), so five more runs right after, each alternating with release 0.52.0's server, compare the two: Avant at 81,170 (0.52.0's 81,258, faster in two of the five rounds) and h2o at 79,402.

| Server | Messages per second | Peak memory |
| --- | ---: | ---: |
| Avant (`std.http`) | 79,751 | 4.7 MB |
| C (h2o) | 71,798 | 9.0 MB |
| Rust (std, thread per connection) | **88,843** | 2.6 MB |
| Go (`net/http`) | 53,492 | 11.4 MB |
| Crystal (`HTTP::Server`) | 63,826 | 11.4 MB |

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

Valk's garbage-collector benchmark suite, from [Valk](https://github.com/valk-lang/valk) 0.8.5 (`examples/bench/gc`, where it exists for Valk, Go, D and C#), with Avant, Crystal and Java ports; the programs, the runner and the full method are in `bench/valk-gc/` (its README). Seven scenarios, each isolating one cost of a collector, run in one process in upstream's order; each program prints each scenario's own time (`time_us`), and peak memory is GNU `time`'s `%M` of the process. One unmeasured warm-up round, then seven rounds; in each round every row runs once as a fresh process, the order rotating; every run's verification values checked. Measured on 2026-12-02 on the whole machine, Avant release 0.53.0's compiler:

```
date: 2026-12-02T10:32:41Z
kernel: Linux 7.3.4-zabbly+
cpu: AMD EPYC 7351P 16-Core Processor (32 threads)
governor: performance x32
memory: 128789 MB total, 125326 MB available
avant: release 0.53.0 (avant-c-release, sha256 897dab4295d996ba)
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
| Avant `--release` (x86-64-v2, the compiler's default) | 39.7 (38.2–40.0) | 5.12 (5.09–5.15) | 184 (181–185) | 0.443 (0.438–0.454) | 16.9 (16.9–16.9) | 34.3 (33.9–34.6) | 154 (154–155) | 85.8 (85.8–86.0) |
| Avant `--release --cpu=v3` | 39.7 (38.0–39.9) | 5.11 (5.09–5.13) | 182 (181–184) | 0.457 (0.448–0.559) | 16.9 (16.9–16.9) | 34.0 (33.7–34.7) | 154 (153–189) | 85.9 (85.6–85.9) |
| Valk 0.8.5 `--release` | 39.9 (39.6–41.0) | 0.865 (0.841–0.903) | 171 (168–174) | 85.5 (84.8–85.8) | 21.1 (21.0–21.2) | 19.7 (19.1–20.6) | 110 (109–132) | 81.1 (81.1–81.2) |
| Go | 371 (367–373) | 16845 (16618–16972) | 272 (268–276) | 278 (13.8–329) | 16.9 (16.9–17.0) | 327 (318–331) | 801 (777–847) | 44.3 (43.0–44.8) |
| D (LDC `-O3 -release -boundscheck=off`) | 452 (449–453) | 5179 (5151–5383) | 462 (459–468) | 27.9 (27.7–28.2) | 23.6 (22.9–24.3) | 303 (300–305) | 794 (793–799) | 160.9 (160.9–161.2) |
| C# (.NET, tiered JIT) | 226 (221–227) | 9385 (9255–9525) | 591 (589–595) | 75.3 (73.2–79.6) | 32.6 (32.5–33.0) | 124 (123–127) | 408 (407–416) | 156.6 (156.0–156.9) |
| Crystal `--release` (new port) | 336 (316–340) | 3753 (3730–4210) | 326 (321–336) | 6.59 (6.33–7.60) | 26.6 (24.8–26.8) | 108 (99.6–110) | 284 (283–284) | 185.7 (185.2–185.7) |
| Java (G1, new port) | 147 (145–148) | 16088 (15816–16789) | 417 (379–447) | 20.8 (19.6–21.1) | 25.0 (25.0–25.1) | 119 (115–129) | 225 (216–246) | 254.6 (254.3–255.1) |

**Table 2.** Avant against Valk, scenario by scenario (Table 1's runs)

| Scenario | Avant row | Avant, ms | Valk, ms | Avant ÷ Valk (medians) | Verdict (all runs) |
| --- | --- | --- | --- | --- | --- |
| 1 short-lived | Avant `--release` | 39.7 (38.2–40.0) | 39.9 (39.6–41.0) | 0.99 | ranges overlap |
| 1 short-lived | Avant `--release --cpu=v3` | 39.7 (38.0–39.9) | 39.9 (39.6–41.0) | 0.99 | ranges overlap |
| 2 stable collects | Avant `--release` | 5.12 (5.09–5.15) | 0.865 (0.841–0.903) | 5.92 | trails |
| 2 stable collects | Avant `--release --cpu=v3` | 5.11 (5.09–5.13) | 0.865 (0.841–0.903) | 5.91 | trails |
| 3 build chain | Avant `--release` | 184 (181–185) | 171 (168–174) | 1.08 | trails |
| 3 build chain | Avant `--release --cpu=v3` | 182 (181–184) | 171 (168–174) | 1.07 | trails |
| 4 free chain | Avant `--release` | 0.443 (0.438–0.454) | 85.5 (84.8–85.8) | 0.01 | leads |
| 4 free chain | Avant `--release --cpu=v3` | 0.457 (0.448–0.559) | 85.5 (84.8–85.8) | 0.01 | leads |
| 5 mutate links | Avant `--release` | 16.9 (16.9–16.9) | 21.1 (21.0–21.2) | 0.80 | leads |
| 5 mutate links | Avant `--release --cpu=v3` | 16.9 (16.9–16.9) | 21.1 (21.0–21.2) | 0.80 | leads |
| 6 churn + live | Avant `--release` | 34.3 (33.9–34.6) | 19.7 (19.1–20.6) | 1.74 | trails |
| 6 churn + live | Avant `--release --cpu=v3` | 34.0 (33.7–34.7) | 19.7 (19.1–20.6) | 1.72 | trails |
| 7 tree churn | Avant `--release` | 154 (154–155) | 110 (109–132) | 1.41 | trails |
| 7 tree churn | Avant `--release --cpu=v3` | 154 (153–189) | 110 (109–132) | 1.41 | trails |

Peak RSS beside these times (one process runs the seven scenarios, so it has one peak; Table 1's runs, medians): Avant `--release` 85.8 MB (÷ Valk 1.06); Avant `--release --cpu=v3` 85.9 MB (÷ Valk 1.06); Valk 81.1 MB. Per scenario: Table 10.

A verdict is `leads` when Avant's slowest run is faster than Valk's fastest, `trails` when Avant's fastest is slower than Valk's slowest, `ranges overlap` otherwise.

**Table 3.** The labelled variants: `time_us` of each scenario, in ms, median (minimum–maximum), and the process's peak RSS; each variant under the row it is read against

| Row | 1 short-lived | 2 stable collects | 3 build chain | 4 free chain | 5 mutate links | 6 churn + live | 7 tree churn | Peak RSS, MB (the process) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Avant `--release` (x86-64-v2, the compiler's default) | 39.7 (38.2–40.0) | 5.12 (5.09–5.15) | 184 (181–185) | 0.443 (0.438–0.454) | 16.9 (16.9–16.9) | 34.3 (33.9–34.6) | 154 (154–155) | 85.8 (85.8–86.0) |
| Avant `--release --cpu=baseline` | 39.8 (37.6–39.9) | 5.12 (5.08–5.15) | 184 (180–189) | 0.454 (0.442–0.459) | 16.9 (16.9–16.9) | 34.1 (33.7–36.9) | 153 (153–153) | 85.8 (85.8–85.9) |
| Avant, young collections (not complete collections) | 38.3 (38.1–39.6) | 5.13 (5.10–6.02) | 183 (180–185) | 6.15 (6.02–6.18) | 16.9 (16.8–16.9) | 26.2 (26.1–26.4) | 159 (159–160) | 104.4 (104.4–104.4) |
| Avant `--release --cpu=v3` | 39.7 (38.0–39.9) | 5.11 (5.09–5.13) | 182 (181–184) | 0.457 (0.448–0.559) | 16.9 (16.9–16.9) | 34.0 (33.7–34.7) | 154 (153–189) | 85.9 (85.6–85.9) |
| Avant `--cpu=v3`, young collections (not complete) | 38.4 (38.2–39.9) | 5.12 (5.11–5.27) | 182 (180–184) | 6.14 (6.01–6.28) | 16.9 (16.8–16.9) | 26.2 (25.8–26.3) | 159 (159–174) | 104.4 (104.3–104.6) |
| Avant with hints (`gc.hold`, `gc.collect()`) | 38.3 (38.1–39.7) | 5.11 (5.07–5.14) | 278 (261–292) | 2.35 (2.31–2.41) | 17.0 (17.0–17.1) | 41.0 (40.2–42.8) | 134 (133–136) | 127.8 (127.6–127.9) |
| Avant `--cpu=v3` with hints | 38.5 (38.0–39.8) | 5.11 (5.07–5.31) | 273 (248–285) | 2.35 (2.32–2.48) | 17.0 (17.0–17.0) | 40.6 (40.3–42.8) | 133 (133–136) | 127.8 (127.8–128.0) |
| Valk 0.8.5 `--release` | 39.9 (39.6–41.0) | 0.865 (0.841–0.903) | 171 (168–174) | 85.5 (84.8–85.8) | 21.1 (21.0–21.2) | 19.7 (19.1–20.6) | 110 (109–132) | 81.1 (81.1–81.2) |
| Valk `--release --no-regions` | 41.2 (39.6–41.6) | 0.852 (0.790–0.891) | 167 (167–170) | 85.4 (84.8–85.7) | 21.1 (21.1–21.2) | 19.8 (19.1–20.0) | 216 (215–216) | 81.1 (81.1–81.1) |
| Go | 371 (367–373) | 16845 (16618–16972) | 272 (268–276) | 278 (13.8–329) | 16.9 (16.9–17.0) | 327 (318–331) | 801 (777–847) | 44.3 (43.0–44.8) |
| Go, plain sink (no atomic store) | 341 (340–344) | 16872 (16677–16969) | 272 (267–275) | 17.9 (16.3–280) | 16.9 (16.8–17.0) | 316 (309–324) | 788 (751–866) | 43.9 (43.4–44.3) |
| Go, `FreeOSMemory` outside scenario 4's timer | 370 (368–373) | 16889 (16773–16996) | 272 (268–277) | 15.6 (8.80–328) | 16.9 (16.8–17.0) | 321 (316–329) | 804 (744–825) | 43.8 (43.2–44.3) |
| Go, `GOGC=off` (upstream's README variant) | 362 (360–377) | 16822 (16785–16867) | 178 (172–183) | 18.6 (14.5–21.3) | 16.9 (16.9–16.9) | 224 (219–228) | 737 (724–757) | 225.5 (224.7–225.7) |
| D (LDC `-O3 -release -boundscheck=off`) | 452 (449–453) | 5179 (5151–5383) | 462 (459–468) | 27.9 (27.7–28.2) | 23.6 (22.9–24.3) | 303 (300–305) | 794 (793–799) | 160.9 (160.9–161.2) |
| D, `GC.minimize` outside scenario 4's timer | 452 (449–458) | 5191 (5138–5345) | 459 (457–461) | 3.69 (3.59–4.18) | 23.5 (23.3–24.4) | 302 (302–304) | 792 (789–794) | 161.1 (160.9–161.2) |
| C# (.NET, tiered JIT) | 226 (221–227) | 9385 (9255–9525) | 591 (589–595) | 75.3 (73.2–79.6) | 32.6 (32.5–33.0) | 124 (123–127) | 408 (407–416) | 156.6 (156.0–156.9) |
| C#, `DOTNET_TieredCompilation=0` | 186 (180–188) | 9532 (9337–9586) | 591 (589–596) | 72.7 (72.0–75.1) | 18.3 (18.0–18.5) | 106 (105–108) | 365 (361–369) | 151.5 (150.8–151.7) |
| Java (G1, new port) | 147 (145–148) | 16088 (15816–16789) | 417 (379–447) | 20.8 (19.6–21.1) | 25.0 (25.0–25.1) | 119 (115–129) | 225 (216–246) | 254.6 (254.3–255.1) |
| Java, `-XX:+UseParallelGC` | 193 (193–196) | 13474 (13426–13550) | 33.9 (31.7–35.0) | 10.7 (10.2–10.8) | 25.5 (25.1–25.6) | 62.5 (59.2–67.6) | 273 (272–340) | 366.0 (365.5–366.3) |

**Table 4.** Whole process (the seven scenarios): wall time and peak RSS, median (minimum–maximum)

| Row | Runs | Wall, s (shell clock around the launch) | Elapsed, s (GNU time `%e`) | Peak RSS, MB (GNU time `%M`) |
| --- | --- | --- | --- | --- |
| Avant `--release` (x86-64-v2, the compiler's default) | 7 | 0.514 (0.509–0.518) | 0.50 (0.49–0.50) | 85.8 (85.8–86.0) |
| Avant `--release --cpu=v3` | 7 | 0.511 (0.508–0.546) | 0.49 (0.49–0.53) | 85.9 (85.6–85.9) |
| Valk 0.8.5 `--release` | 7 | 0.535 (0.530–0.560) | 0.52 (0.51–0.54) | 81.1 (81.1–81.2) |
| Go | 7 | 19.090 (18.964–19.298) | 19.07 (18.95–19.27) | 44.3 (43.0–44.8) |
| D (LDC `-O3 -release -boundscheck=off`) | 7 | 7.432 (7.401–7.635) | 7.41 (7.38–7.62) | 160.9 (160.9–161.2) |
| C# (.NET, tiered JIT) | 7 | 11.110 (10.968–11.243) | 11.09 (10.95–11.22) | 156.6 (156.0–156.9) |
| Crystal `--release` (new port) | 7 | 5.015 (4.977–5.491) | 5.00 (4.96–5.47) | 185.7 (185.2–185.7) |
| Java (G1, new port) | 7 | 17.354 (17.050–18.010) | 17.34 (17.03–17.99) | 254.6 (254.3–255.1) |
| Avant `--release --cpu=baseline` | 7 | 0.513 (0.509–0.517) | 0.50 (0.49–0.50) | 85.8 (85.8–85.9) |
| Avant, young collections (not complete collections) | 7 | 0.554 (0.550–0.556) | 0.54 (0.53–0.54) | 104.4 (104.4–104.4) |
| Avant `--cpu=v3`, young collections (not complete) | 7 | 0.553 (0.549–0.570) | 0.54 (0.53–0.55) | 104.4 (104.3–104.6) |
| Avant with hints (`gc.hold`, `gc.collect()`) | 7 | 0.645 (0.631–0.664) | 0.63 (0.61–0.65) | 127.8 (127.6–127.9) |
| Avant `--cpu=v3` with hints | 7 | 0.641 (0.619–0.654) | 0.62 (0.60–0.63) | 127.8 (127.8–128.0) |
| Valk `--release --no-regions` | 7 | 0.639 (0.636–0.642) | 0.62 (0.62–0.62) | 81.1 (81.1–81.1) |
| Go, plain sink (no atomic store) | 7 | 18.981 (18.823–19.216) | 18.96 (18.80–19.20) | 43.9 (43.4–44.3) |
| Go, `FreeOSMemory` outside scenario 4's timer | 7 | 19.015 (18.877–19.428) | 19.00 (18.86–19.41) | 43.8 (43.2–44.3) |
| Go, `GOGC=off` (upstream's README variant) | 7 | 18.704 (18.658–18.764) | 18.69 (18.64–18.75) | 225.5 (224.7–225.7) |
| D, `GC.minimize` outside scenario 4's timer | 7 | 7.438 (7.380–7.594) | 7.42 (7.36–7.58) | 161.1 (160.9–161.2) |
| C#, `DOTNET_TieredCompilation=0` | 7 | 11.155 (10.956–11.222) | 11.14 (10.94–11.20) | 151.5 (150.8–151.7) |
| Java, `-XX:+UseParallelGC` | 7 | 14.371 (14.301–14.428) | 14.35 (14.28–14.41) | 366.0 (365.5–366.3) |

**Table 5.** Scenario-isolated builds, one scenario per process: `time_us`, in ms, median (minimum–maximum), and beside it the median peak RSS of the process that ran the scenario (its range in Table 6). Scenario 8 is added by Avant and is not part of Valk's suite

| Row | 1 short-lived | 2 stable collects | 3 build chain | 4 free chain | 5 mutate links | 6 churn + live | 7 tree churn | 8 reverse links (added) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Avant `--release` (x86-64-v2, the compiler's default) | 40.2 (37.2–40.5) · 3.4 MB | 1.19 (1.18–1.21) · 12.1 MB | 185 (183–190) · 85.4 MB | 0.480 (0.463–0.491) · 85.7 MB | 16.9 (16.8–16.9) · 5.9 MB | 26.8 (26.7–27.2) · 20.4 MB | 153 (153–154) · 6.6 MB | 23.3 (23.2–23.4) · 7.7 MB |
| Avant `--release --cpu=v3` | 38.5 (37.4–39.0) · 3.4 MB | 1.18 (1.18–1.21) · 12.2 MB | 187 (184–192) · 85.4 MB | 0.483 (0.478–0.498) · 85.6 MB | 16.9 (16.8–16.9) · 5.9 MB | 26.7 (26.5–26.8) · 20.4 MB | 154 (154–154) · 6.7 MB | 23.4 (23.2–23.5) · 7.7 MB |
| Valk 0.8.5 `--release` | 40.7 (40.0–41.0) · 4.2 MB | 0.932 (0.889–1.04) · 9.9 MB | 156 (154–164) · 80.9 MB | 84.7 (84.1–84.9) · 81.2 MB | 21.2 (21.1–21.3) · 5.1 MB | 20.3 (19.9–20.9) · 11.7 MB | 101 (100–123) · 2.9 MB | 315 (315–315) · 7.7 MB |
| Go | 373 (370–381) · 7.6 MB | 16764 (16650–16893) · 7.4 MB | 394 (384–409) · 43.1 MB | 92.7 (59.0–116) · 43.9 MB | 16.9 (16.8–16.9) · 4.6 MB | 462 (451–486) · 14.4 MB | 835 (686–863) · 8.3 MB | 19.1 (18.9–21.6) · 4.6 MB |
| D (LDC `-O3 -release -boundscheck=off`) | 458 (450–473) · 4.2 MB | 5205 (5095–12630) · 19.2 MB | 539 (532–545) · 159.2 MB | 29.2 (28.4–36.6) · 161.2 MB | 22.1 (19.7–23.0) · 9.7 MB | 337 (335–342) · 39.2 MB | 732 (721–739) · 8.4 MB | 26.6 (25.1–28.0) · 9.7 MB |
| C# (.NET, tiered JIT) | 223 (218–226) · 39.9 MB | 9128 (9093–9226) · 45.1 MB | 551 (547–562) · 151.3 MB | 40.7 (37.2–41.5) · 151.1 MB | 37.9 (37.5–38.2) · 43.9 MB | 150 (148–151) · 54.2 MB | 390 (377–396) · 38.9 MB | 70.5 (70.4–70.7) · 43.9 MB |
| Crystal `--release` (new port) | 342 (327–345) · 3.9 MB | 3725 (3697–4182) · 19.2 MB | 351 (344–355) · 168.4 MB | 7.59 (6.61–326) · 168.2 MB | 28.3 (25.5–28.9) · 9.7 MB | 176 (173–178) · 37.4 MB | 553 (527–559) · 4.4 MB | 29.1 (28.0–29.8) · 9.6 MB |
| Java (G1, new port) | 147 (145–149) · 176.5 MB | 15869 (15657–15975) · 101.0 MB | 100 (99.1–102) · 123.3 MB | 28.4 (27.5–28.7) · 156.4 MB | 26.1 (25.6–26.5) · 85.9 MB | 135 (133–137) · 115.6 MB | 347 (341–354) · 287.3 MB | 29.5 (29.3–31.3) · 86.1 MB |

**Table 6.** Scenario-isolated builds: peak RSS of the process that ran the scenario, MB, median (minimum–maximum). Scenario 4's process also ran scenario 3

| Row | 1 short-lived | 2 stable collects | 3 build chain | 4 free chain | 5 mutate links | 6 churn + live | 7 tree churn | 8 reverse links (added) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Avant `--release` (x86-64-v2, the compiler's default) | 3.4 (3.4–3.4) | 12.1 (12.1–12.4) | 85.4 (85.4–85.6) | 85.7 (85.6–85.9) | 5.9 (5.9–6.1) | 20.4 (20.4–20.4) | 6.6 (6.6–6.7) | 7.7 (7.6–7.8) |
| Avant `--release --cpu=v3` | 3.4 (3.4–3.6) | 12.2 (12.1–12.2) | 85.4 (85.4–85.6) | 85.6 (85.6–85.8) | 5.9 (5.9–5.9) | 20.4 (20.4–20.4) | 6.7 (6.6–6.9) | 7.7 (7.6–7.9) |
| Valk 0.8.5 `--release` | 4.2 (4.1–4.2) | 9.9 (9.9–9.9) | 80.9 (80.9–80.9) | 81.2 (81.1–81.2) | 5.1 (5.1–5.2) | 11.7 (11.6–11.7) | 2.9 (2.9–2.9) | 7.7 (7.6–7.7) |
| Go | 7.6 (6.9–7.8) | 7.4 (6.9–8.6) | 43.1 (42.6–43.1) | 43.9 (43.4–44.1) | 4.6 (4.4–4.6) | 14.4 (14.4–14.8) | 8.3 (7.9–8.6) | 4.6 (4.4–4.6) |
| D (LDC `-O3 -release -boundscheck=off`) | 4.2 (4.1–4.4) | 19.2 (19.0–19.4) | 159.2 (159.2–159.3) | 161.2 (161.1–161.3) | 9.7 (9.4–9.7) | 39.2 (39.2–39.5) | 8.4 (8.0–8.5) | 9.7 (9.4–9.7) |
| C# (.NET, tiered JIT) | 39.9 (39.7–40.0) | 45.1 (44.4–45.6) | 151.3 (150.9–151.5) | 151.1 (150.6–151.4) | 43.9 (43.5–44.1) | 54.2 (53.8–54.5) | 38.9 (38.5–39.1) | 43.9 (43.7–44.4) |
| Crystal `--release` (new port) | 3.9 (3.7–4.0) | 19.2 (18.9–19.4) | 168.4 (168.2–168.4) | 168.2 (168.0–168.4) | 9.7 (9.4–9.9) | 37.4 (37.0–37.5) | 4.4 (4.4–4.5) | 9.6 (9.5–10.0) |
| Java (G1, new port) | 176.5 (176.4–177.2) | 101.0 (100.5–101.4) | 123.3 (123.0–123.5) | 156.4 (155.9–157.1) | 85.9 (85.2–86.3) | 115.6 (115.0–115.9) | 287.3 (286.4–287.7) | 86.1 (85.3–86.6) |

**Table 10.** The scoreboard, isolated (Table 5's runs): Avant against Valk and Go, time and peak RSS per scenario

| Scenario | Avant, ms | Avant, MB | Valk, ms | Valk, MB | Go, ms | Go, MB | ÷ Valk, time | ÷ Valk, memory | against Valk (all runs) | ÷ Go, time | ÷ Go, memory | against Go (all runs) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1 short-lived | 40.2 (37.2–40.5) | 3.4 (3.4–3.4) | 40.7 (40.0–41.0) | 4.2 (4.1–4.2) | 373 (370–381) | 7.6 (6.9–7.8) | 0.99 | 0.82 | ranges overlap | 0.11 | 0.45 | leads |
| 2 stable collects | 1.19 (1.18–1.21) | 12.1 (12.1–12.4) | 0.932 (0.889–1.04) | 9.9 (9.9–9.9) | 16764 (16650–16893) | 7.4 (6.9–8.6) | 1.27 | 1.22 | trails | 0.00 | 1.65 | leads |
| 3 build chain | 185 (183–190) | 85.4 (85.4–85.6) | 156 (154–164) | 80.9 (80.9–80.9) | 394 (384–409) | 43.1 (42.6–43.1) | 1.19 | 1.06 | trails | 0.47 | 1.98 | leads |
| 4 free chain | 0.480 (0.463–0.491) | 85.7 (85.6–85.9) | 84.7 (84.1–84.9) | 81.2 (81.1–81.2) | 92.7 (59.0–116) | 43.9 (43.4–44.1) | 0.01 | 1.06 | leads | 0.01 | 1.95 | leads |
| 5 mutate links | 16.9 (16.8–16.9) | 5.9 (5.9–6.1) | 21.2 (21.1–21.3) | 5.1 (5.1–5.2) | 16.9 (16.8–16.9) | 4.6 (4.4–4.6) | 0.80 | 1.16 | leads | 1.00 | 1.28 | ranges overlap |
| 6 churn + live | 26.8 (26.7–27.2) | 20.4 (20.4–20.4) | 20.3 (19.9–20.9) | 11.7 (11.6–11.7) | 462 (451–486) | 14.4 (14.4–14.8) | 1.32 | 1.75 | trails | 0.06 | 1.42 | leads |
| 7 tree churn | 153 (153–154) | 6.6 (6.6–6.7) | 101 (100–123) | 2.9 (2.9–2.9) | 835 (686–863) | 8.3 (7.9–8.6) | 1.52 | 2.27 | trails | 0.18 | 0.80 | leads |
| 8 reverse links (added) | 23.3 (23.2–23.4) | 7.7 (7.6–7.8) | 315 (315–315) | 7.7 (7.6–7.7) | 19.1 (18.9–21.6) | 4.6 (4.4–4.6) | 0.07 | 0.99 | leads | 1.22 | 1.66 | trails |

Avant is the `--release` row. Memory is the peak RSS of the process that ran the scenario (scenario 4's also ran 3). The verdicts are Table 2's, on time.

## Standard library (SQLite and TLS)

Two cross-language micro-suites (`bench/sqlite/run.sh` and `bench/tls/run.sh`) measure Avant's `std.sqlite` and `std.tls` bindings against equivalent implementations in C, Rust, Go and Crystal on the same machine (AMD EPYC 7351P, 2.4 GHz, boost off), 2026-12-03, median (minimum–maximum) of 5 runs per language. Toolchains: Avant 0.55.0 (`--release --cpu=v3`), Clang 21.1.8 (`-O3 -march=x86-64-v3`), rustc 1.93.1 (`-C opt-level=3 -C target-cpu=x86-64-v3`), Go 1.26.0, Crystal 1.21.1 (`--release --no-debug --mcpu=x86-64-v3`), OpenSSL 3.5.5.

As with the library-backed rows of LangArena ([Reading these numbers](#reading-these-numbers)), most of the CPU time in both suites is spent inside SQLite or OpenSSL (or Go's `crypto/tls`). These tables measure how much overhead each language's binding, FFI transitions, blocking-call safepoints, and string/byte wrappers add on top of the underlying engine.

### std.sqlite

Every language links the same vendored SQLite 3.54.1 amalgamation (`runtime/build/sqlite3_amalg.o`, compiled with `-O3`) and produces the exact same checksum (`9581478676`) over five phases: 100,000 parameterized inserts in one transaction (`bulk`), 50,000 indexed point lookups (`lookup`), a 50,000-row range scan reading text, float, and blob columns (`scan`), 10,000 updates plus a rolled-back transaction (`upd`), and 2,000 inserts into a file-backed WAL database (`wal`). Time in ms, peak memory from `/usr/bin/time` (`ru_maxrss`); lower is better.

| Language | Total (ms) | Bulk (ms) | Lookup (ms) | Scan (ms) | Update (ms) | WAL (ms) | Peak RSS (MB) | × C |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| C (Clang) | **315** (312–316) | 155 (153–156) | **75** (74–76) | **42** (42–43) | **26** (26–27) | **14** (14–14) | **10.2** (10.1–10.2) | 1.00× |
| Rust | 335 (335–336) | **153** (152–153) | 85 (84–86) | 55 (55–55) | **26** (26–26) | **14** (14–14) | 10.5 (10.4–10.5) | 1.06× |
| Avant (`std.sqlite`) | 350 (348–354) | 159 (158–161) | 89 (88–90) | 56 (54–57) | 30 (30–30) | 15 (14–15) | 11.7 (11.6–11.7) | 1.11× |
| Crystal | 376 (375–378) | 185 (183–186) | 88 (88–89) | 58 (57–59) | 27 (27–28) | 16 (15–16) | 11.5 (11.3–11.8) | 1.19× |
| Go (CGO) | 668 (666–676) | 280 (280–284) | 156 (156–158) | 162 (162–163) | 38 (38–41) | 28 (28–35) | 16.5 (16.0–16.5) | 2.12× |

Avant runs every SQLite call that can touch disk or locks (`open`, `exec`, `prepare`, `step`, `reset`, `close`) in blocking mode so concurrent tasks and GC safepoints never stall; across ~200,000 FFI calls that adds ~35 ms over raw C (+11%, within 4% of Rust) and avoids CGO's per-call boundary cost (Go is 2.12× C).

### std.tls

Avant, C, Rust and Crystal link the system OpenSSL 3.5.5 (`-lssl -lcrypto`); Go uses its pure-Go `crypto/tls` standard library. Each binary runs a self-contained loopback server and client over three phases using a freshly generated 2048-bit RSA certificate: 128 MiB bulk streaming transfer (`bulk`), 200 sequential TLS handshakes (`hs`), and 5,000 × 64-byte request/response echo round-trips (`echo`). Time in ms, peak memory from `/usr/bin/time` (`ru_maxrss`); lower is better.

| Language | Total (ms) | 128 MiB bulk (ms) | 200 handshakes (ms) | 5,000 × 64 B echo (ms) | Peak RSS (MB) | × C |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Avant (`std.tls`) | **1055** (1021–1082) | 193 (162–195) | **632** (631–651) | 223 (220–240) | 10.2 (10.1–11.0) | 0.99× |
| C (Clang) | 1071 (1061–1102) | 210 (209–235) | 633 (629–647) | 215 (213–230) | **8.2** (7.9–8.3) | 1.00× |
| Rust | 1071 (1043–1108) | 211 (147–257) | **632** (630–674) | 215 (213–228) | 8.8 (8.5–8.9) | 1.00× |
| Go (`crypto/tls`) | 1105 (1089–1122) | **181** (171–200) | 764 (760–767) | **154** (154–159) | 12.3 (11.7–12.6) | 1.03× |
| Crystal | 3230 (3211–3245) | 270 (268–278) | 2738 (2721–2743) | 205 (203–206) | 22.3 (22.2–31.4) | 3.02× |

Avant, C and Rust all sit within noise of one another (~1,055–1,071 ms total, 632–633 ms for 200 RSA-2048 handshakes); Avant's echo phase is ~8 ms (+3.7%) over C due to per-read GC `Bytes` allocation. Go's `crypto/tls` leads on bulk throughput (181 ms) and small-packet echo (154 ms, no C boundary) while trailing OpenSSL on RSA handshakes (764 ms vs 632 ms). Crystal's `OpenSSL::SSL::Socket` spends 2,738 ms in the 200-handshake phase (creating a fresh SSL context/socket wrapper per connection).
