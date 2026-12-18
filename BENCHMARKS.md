# Avant benchmarks

The full measurements behind the four tables of the README's [Benchmarks](README.md#benchmarks) section: how each number was taken, the per-task tables, where Avant loses, the peak memory read two ways, and the notes needed before quoting any of them.

## Contents

- [LangArena](#langarena)
- [Where Avant loses](#where-avant-loses)
- [The second half (52 additional tasks)](#the-second-half-52-additional-tasks)
  - [Where Avant loses (second half)](#where-avant-loses-second-half)
- [Compilation times](#compilation-times)
- [HTTP and WebSocket servers](#http-and-websocket-servers)
- [Reading these numbers](#reading-these-numbers)
- [Garbage collector](#garbage-collector)
- [Real World (outcome-first suite)](#real-world-outcome-first-suite)
- [Core Internals](#core-internals)
- [Standard library (SQLite and TLS)](#standard-library-sqlite-and-tls)
  - [std.sqlite](#stdsqlite)
  - [std.tls](#stdtls)

Each table names its machine and day (all on a server, AMD EPYC 7351P, with boost off). Every language is an optimized build; losses are printed as plainly as wins. Read [Reading these numbers](#reading-these-numbers) before quoting any.

## LangArena

[LangArena](https://github.com/kostya/LangArena) runs the same tasks in many languages. Seconds, lower is better; **bold** is the best of the five. Each task is one process: wall-clock time and peak memory (`ru_maxrss`, and the exact peak beside it, below). The server: AMD EPYC 7351P (Zen 1, 16 cores, 32 threads), boost off at a fixed 2.4 GHz, governor `performance`. Avant: 2026-12-18, release 0.81.0, `--release --cpu=v3`, the median of 3 rounds for wall time and `ru_maxrss` (total compile time 16.381 s across all 50 tasks), all 50 checksums correct; the others: 2026-11-14 (with their exact peaks measured on 2026-12-02).

| Language | 50 tasks (s) | Average peak memory (`ru_maxrss`) | Average peak memory (exact) | time × Avant | peak memory × Avant (`ru_maxrss`) | peak memory × Avant (exact) | time, geometric mean × Avant |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Avant | **79.712** | 24.1 MB | 27.1 MB | 1.00× | 1.00× | 1.00× | 1.00× |
| C (Clang) | 138.008 | **23.0 MB** | 23.2 MB | 1.73× | 0.95× | 0.86× | 1.79× |
| C (GCC) | 143.231 | 23.0 MB | **23.1 MB** | 1.80× | 0.95× | 0.85× | 1.86× |
| Rust | 137.709 | 29.3 MB | 29.6 MB | 1.73× | 1.22× | 1.09× | 1.82× |
| Crystal | 194.527 | 65.2 MB | 65.5 MB | 2.44× | 2.71× | 2.42× | 2.76× |
| Go | 311.401 | 62.8 MB | 65.1 MB | 3.91× | 2.61× | 2.40× | 3.36× |

The geometric-mean column is the mean over the 50 tasks of each task's time over Avant's, so every task weighs alike; the total is dominated by the longest tasks.

**Read the total task by task**: ten rows call a library (†), C's two A* rows are not the references' algorithm (‡), and two rows carry collection hints ([Reading these numbers](#reading-these-numbers)).

| Task | Avant | C | Rust | Crystal | Go |
| --- | ---: | ---: | ---: | ---: | ---: |
| `Binarytrees::Obj` | **1.091** | 6.487 | 6.849 | 2.925 | 6.155 |
| `Binarytrees::Arena` | 1.055 | 1.039 | **0.908** | 1.653 | 0.953 |
| `Brainfuck::Array` | **2.326** | 3.455 | 4.066 | 7.098 | 3.837 |
| `Brainfuck::Recursion` | **4.346** | 4.721 | 5.276 | 4.689 | 5.132 |
| `Matmul::Single` | **2.111** | 11.101 | 11.558 | 11.829 | 12.492 |
| `Matmul::T4` | **0.731** | 2.924 | 3.015 | 4.757 | 7.838 |
| `Matmul::T8` | **0.487** | 1.587 | 1.644 | 4.544 | 4.070 |
| `Matmul::T16` | **0.534** | 0.830 | 1.065 | 3.608 | 2.139 |
| `Base64::Encode` † | 0.543 | **0.497** | 1.041 | 3.490 | 5.941 |
| `Base64::Decode` † | **0.446** | 0.573 | 0.977 | 3.351 | 3.958 |
| `Json::Generate` | **0.527** | 1.554 | 0.670 | 2.979 | 3.592 |
| `Json::ParseDom` † | 0.301 | **0.292** | 4.273 | 1.710 | 5.128 |
| `Json::ParseMapping` † | **0.661** | 0.746 | 1.157 | 4.371 | 8.027 |
| `CSV::Parse` | **1.678** | 6.257 | 2.789 | 9.475 | 8.802 |
| `Etc::Sieve` | **1.706** | 1.893 | 1.916 | 4.490 | 3.792 |
| `Etc::TextRaytracer` | **2.348** | 3.250 | 2.538 | 3.525 | 4.135 |
| `Etc::NeuralNet` | 2.793 | **2.654** | 2.967 | 3.137 | 4.717 |
| `Etc::CacheSimulation` | **1.215** | 2.243 | 2.077 | 4.198 | 5.057 |
| `Etc::GameOfLife` | **2.072** | 3.577 | 3.606 | 6.274 | 2.488 |
| `Etc::Words` | **1.291** | 4.621 | 2.481 | 2.300 | 2.949 |
| `Etc::LogParser` † | **0.738** | 1.345 | 0.864 | 2.942 | 79.266 |
| `Template::Regex` † | **1.192** | 3.200 | 8.642 | 4.342 | 21.198 |
| `Template::Parse` | **1.103** | 2.479 | 2.802 | 6.547 | 2.551 |
| `Sort::Quick` | 2.762 | 2.651 | **2.640** | 3.635 | 2.915 |
| `Sort::Merge` | **2.196** | 2.394 | 3.303 | 5.566 | 3.589 |
| `Sort::Self` | **0.576** | 4.487 | 1.544 | 2.453 | 3.063 |
| `Graph::BFS` | 3.116 | **2.425** | 2.895 | 4.292 | 5.223 |
| `Graph::DFS` | 2.705 | **2.133** | 2.531 | 3.782 | 3.300 |
| `Graph::AStar` | **2.584** | 5.225 ‡ | 5.525 | 4.678 | 10.289 |
| `Hash::SHA256` | **0.564** | 2.246 | 2.144 | 2.263 | 2.559 |
| `Hash::CRC32` † | **0.041** | 1.943 | 1.950 | 1.940 | 9.272 |
| `Calculator::Ast` | **0.684** | 2.739 | 1.639 | 1.333 | 2.132 |
| `Calculator::Interpreter` | **1.495** | 2.830 | 2.167 | 2.102 | 1.799 |
| `Maze::Generator` | **1.167** | 1.226 | 2.027 | 5.454 | 3.396 |
| `Maze::BFS` | 1.423 | **1.317** | 2.117 | 6.553 | 4.350 |
| `Maze::AStar` | **1.902** | 3.557 ‡ | 2.590 | 7.896 | 7.585 |
| `CLBG::Fannkuchredux` | **2.121** | 2.680 | 2.398 | 2.455 | 2.598 |
| `CLBG::Mandelbrot` | 2.268 | 2.188 | 2.304 | 2.251 | **2.178** |
| `CLBG::Nbody` | 3.519 | 3.516 | **3.280** | 3.566 | 4.008 |
| `CLBG::Spectralnorm` | **1.996** | 2.724 | 2.729 | 2.874 | 2.712 |
| `Compress::BWTEncode` † | 0.988 | 1.717 | **0.979** | 3.335 | 4.607 |
| `Compress::BWTDecode` † | **3.245** | 3.691 | 4.109 | 4.159 | 6.540 |
| `Compress::HuffEncode` | 1.716 | 1.943 | **1.605** | 2.468 | 2.520 |
| `Compress::HuffDecode` | **0.993** | 1.037 | 1.576 | 2.481 | 3.471 |
| `Compress::ArithEncode` | 2.700 | 2.679 | **2.633** | 3.306 | 2.871 |
| `Compress::ArithDecode` | 2.346 | **2.330** | 3.327 | 2.574 | 2.554 |
| `Compress::LZWEncode` | **1.448** | 3.278 | 1.616 | 2.475 | 3.937 |
| `Compress::LZWDecode` † | **0.629** | 1.489 | 1.601 | 1.787 | 5.814 |
| `Distance::Jaro` | 2.078 | **2.020** | 2.090 | 2.837 | 2.047 |
| `Distance::NGram` | **1.156** | 4.216 | 1.210 | 1.779 | 1.856 |

† 10 of the 50 rows call a standard-library module or a runtime C helper, as an Avant program written for the task would: `Hash::CRC32` on pure-Avant [std.digest](README.md#stddigest) (PCLMULQDQ SIMD), `Base64::Encode` and `Decode` on pure-Avant [std.base64](README.md#stdbase64) (AVX2/SSSE3 SIMD), `Json::ParseDom` and `ParseMapping` on pure-Avant [std.json](README.md#stdjson) (flat-tape DOM parser with AVX2 string scanning), `Template::Regex` and `Etc::LogParser` on [std.regex](README.md#stdregex) (Avant's in-compiler DFA/PikeVM scanner for literal patterns, vendored PCRE2 for computed/complex patterns), `Compress::BWTEncode` and `BWTDecode` on the runtime's C Burrows-Wheeler transform and inverse, and `Compress::LZWDecode` on the runtime's C buffer copies. None of `Hash::CRC32`, `Base64::*`, or `Json::*` use external C libraries anymore.

## Where Avant loses

Avant is the fastest of these five on 35 of 50 tasks (median task 1.00× the best of the five, 0.88× the best non-Avant, no task more than 1.29× behind). The worst by time multiplier (`Avant ÷ Best non-Avant`):

| Task | Avant (s) | Best Ref (s) | Multiplier | Delta (s) |
| --- | ---: | ---: | ---: | ---: |
| `Graph::BFS` | 3.116 | 2.425 (C (Clang)) | 1.29× | +0.691 |
| `Graph::DFS` | 2.705 | 2.133 (C (Clang)) | 1.27× | +0.572 |
| `Binarytrees::Arena` | 1.055 | 0.908 (Rust) | 1.16× | +0.147 |
| `Base64::Encode` | 0.543 | 0.497 (C (Clang)) | 1.09× | +0.046 |
| `Maze::BFS` | 1.423 | 1.317 (C (Clang)) | 1.08× | +0.106 |
| `CLBG::Nbody` | 3.519 | 3.280 (Rust) | 1.07× | +0.239 |
| `Compress::HuffEncode` | 1.716 | 1.605 (Rust) | 1.07× | +0.111 |
| `Etc::NeuralNet` | 2.793 | 2.654 (C (Clang)) | 1.05× | +0.139 |

The worst by absolute time delta (`Avant − Best non-Avant`):

| Task | Avant (s) | Best Ref (s) | Delta (s) | Multiplier |
| --- | ---: | ---: | ---: | ---: |
| `Graph::BFS` | 3.116 | 2.425 (C (Clang)) | +0.691 | 1.29× |
| `Graph::DFS` | 2.705 | 2.133 (C (Clang)) | +0.572 | 1.27× |
| `CLBG::Nbody` | 3.519 | 3.280 (Rust) | +0.239 | 1.07× |
| `Binarytrees::Arena` | 1.055 | 0.908 (Rust) | +0.147 | 1.16× |
| `Etc::NeuralNet` | 2.793 | 2.654 (C (Clang)) | +0.139 | 1.05× |
| `Sort::Quick` | 2.762 | 2.640 (Rust) | +0.122 | 1.05× |
| `Compress::HuffEncode` | 1.716 | 1.605 (Rust) | +0.111 | 1.07× |
| `Maze::BFS` | 1.423 | 1.317 (C (Clang)) | +0.106 | 1.08× |

By peak memory (`ru_maxrss`): at or below the best on 0 tasks, the median task at 0.00×, 0 tasks more than 1.5× above. The worst by memory multiplier (`Avant RSS ÷ Best Ref RSS`):

| Task | Avant (MB, `ru_maxrss`) | Best Ref (MB) | Multiplier | Delta (MB) |
| --- | ---: | ---: | ---: | ---: |
| `Binarytrees::Obj` | 67.9 | 0.0 (?) | 0.00× | +0.0 |
| `Binarytrees::Arena` | 30.3 | 0.0 (?) | 0.00× | +0.0 |
| `Brainfuck::Array` | 2.7 | 0.0 (?) | 0.00× | +0.0 |
| `Brainfuck::Recursion` | 7.0 | 0.0 (?) | 0.00× | +0.0 |
| `Matmul::Single` | 44.2 | 0.0 (?) | 0.00× | +0.0 |
| `Matmul::T4` | 43.0 | 0.0 (?) | 0.00× | +0.0 |
| `Matmul::T8` | 41.4 | 0.0 (?) | 0.00× | +0.0 |
| `Matmul::T16` | 41.2 | 0.0 (?) | 0.00× | +0.0 |

The worst by absolute memory delta (`Avant RSS − Best Ref RSS`):

| Task | Avant (MB, `ru_maxrss`) | Best Ref (MB) | Delta (MB) | Multiplier |
| --- | ---: | ---: | ---: | ---: |
| `Binarytrees::Obj` | 67.9 | 0.0 (?) | +0.0 | 0.00× |
| `Binarytrees::Arena` | 30.3 | 0.0 (?) | +0.0 | 0.00× |
| `Brainfuck::Array` | 2.7 | 0.0 (?) | +0.0 | 0.00× |
| `Brainfuck::Recursion` | 7.0 | 0.0 (?) | +0.0 | 0.00× |
| `Matmul::Single` | 44.2 | 0.0 (?) | +0.0 | 0.00× |
| `Matmul::T4` | 43.0 | 0.0 (?) | +0.0 | 0.00× |
| `Matmul::T8` | 41.4 | 0.0 (?) | +0.0 | 0.00× |
| `Matmul::T16` | 41.2 | 0.0 (?) | +0.0 | 0.00× |
Most of the small tasks allocate in every run, as their references do; a small program's young generation starts at 1 MiB and grows only when the program needs it, so they read about 3.5 MB where the references read 2 to 4 MB.

Crystal and Go are compiled and garbage-collected too, so trailing either on any task, in time or memory, is a defect. Avant trails on 6:

| Task | Behind |
| --- | --- |
| `Binarytrees::Arena` | time 1.10× Go |
| `Matmul::Single` | memory 1.14× Crystal |
| `Etc::GameOfLife` | memory 1.12× Go |
| `Calculator::Interpreter` | memory 1.03× Go |
| `CLBG::Mandelbrot` | time 1.01× Crystal, time 1.04× Go |
| `Compress::LZWEncode` | memory 1.01× Crystal |

The memory rows are by `ru_maxrss`.

Avant's numbers are the median of three rounds, the others' one run: ratios within a few percent may be noise.

The tables understate allocation-heavy code: the two rows that would be worse are fast because they are hinted ([What allocation costs today](README.md#what-allocation-costs-today)).

## The second half (52 additional tasks)

A separate held-out suite of 52 tasks written for this project (`langarena/second-half/`, not upstream LangArena) covering services and request parsing, large long-lived heaps, indexes and databases, text and UTF-8, serialization, interpreters, simulation, media buffers, and concurrency. Every task uses the same algorithm across all six languages and prints an agreed 32-bit checksum. Measured on the same server (AMD EPYC 7351P, boost off at 2.4 GHz, governor `performance`), Avant release 0.81.0 on 2026-12-18 (`--release --cpu=v3`, total compile time 16.67 s across all 52 tasks plus 1 pure-Avant twin; reference languages measured on 2026-12-15), median of 3 rounds for every language, all 52 checksums matching across all 6 languages. This half is held out of tuning so it shows how well compiler and runtime gains generalize.

| Language | 52 tasks (s) | Average peak memory (`ru_maxrss`) | time × Avant | peak memory × Avant | time, geometric mean × Avant | Combined 102 tasks (s) | Combined × Avant |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Avant | **83.511** | 43.4 MB | 1.00× | 1.00× | 1.00× | **163.223** | 1.00× |
| C (Clang) | 89.566 | 40.5 MB | 1.07× | 0.93× | 1.05× | 227.574 | 1.39× |
| C (GCC) | 91.268 | 40.5 MB | 1.09× | 0.93× | 1.07× | 234.499 | 1.44× |
| Rust | 89.639 | **38.0 MB** | 1.07× | 0.87× | 1.04× | 227.348 | 1.39× |
| Crystal | 116.457 | 56.4 MB | 1.39× | 1.30× | 1.35× | 310.984 | 1.91× |
| Go | 121.751 | 54.2 MB | 1.46× | 1.25× | 1.37× | 433.152 | 2.65× |

Avant is the fastest of the six on the 52-task total (83.511 s vs. 89.566 s C (Clang) and 89.639 s Rust, +0.160 s vs. v0.79.0; average peak memory dropped from 44.4 MB to 43.4 MB), wins on 13 of 52 held-out tasks (median task 1.15× the best non-Avant), and is 1.39×–2.65× faster on the combined 102-task total (163.223 s). The hand-written twin `Json::Requests-Pure` runs in 1.301 s against pure-Avant `std.json`'s `Json::Requests` at 1.200 s.

| Task | Avant | C (Clang) | C (GCC) | Rust | Crystal | Go |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `Hash::XXH64` | 0.891 | 0.669 | 0.660 | **0.594** | 1.330 | 0.802 |
| `Crypto::ChaCha20` | 1.825 | 1.641 | 1.630 | **1.485** | 1.784 | 3.731 |
| `Sort::Radix` | 2.870 | 2.506 | **1.979** | 2.584 | 3.243 | 3.031 |
| `Sort::Records` | 1.954 | 2.182 | 2.160 | 2.197 | **1.793** | 8.013 |
| `Numeric::FFT` | 1.450 | 1.413 | 1.433 | **1.376** | 2.027 | 1.595 |
| `Numeric::BigInt` | 2.091 | 2.055 | 2.054 | **2.018** | 3.187 | 2.387 |
| `Sim::Heat` | 1.436 | **1.428** | 1.444 | 4.690 | 4.950 | 3.087 |
| `Image::Convolve` | 1.637 | **1.310** | 1.678 | 2.710 | 5.461 | 4.767 |
| `Image::Dither` | 1.959 | **1.754** | 1.999 | 1.800 | 2.582 | 2.549 |
| `Numeric::MonteCarlo` | **1.355** | 1.529 | 1.389 | 1.382 | 1.621 | 3.460 |
| `Struct::SkipList` | 2.056 | **1.183** | 1.187 | 2.155 | 3.401 | 2.091 |
| `Graph::Dijkstra` | 1.116 | **1.067** | 1.092 | 1.314 | 1.336 | 2.427 |
| `Graph::PageRank` | 1.212 | 1.218 | **1.204** | 1.279 | 1.752 | 1.586 |
| `Graph::TopoSort` | **1.574** | 2.425 | 2.366 | 1.921 | 2.200 | 1.726 |
| `Db::BTree` | 1.397 | **1.102** | 1.431 | 1.748 | 2.315 | 2.269 |
| `Struct::PersistentMap` | **0.846** | 1.062 | 1.035 | 1.145 | 1.221 | 2.487 |
| `Geom::ConvexHull` | 1.690 | 2.816 | 2.806 | **0.966** | 2.001 | 2.224 |
| `Geom::KDTree` | 1.219 | **1.144** | 1.309 | 1.147 | 1.362 | 1.608 |
| `Graph::MST` | 1.707 | 3.761 | 3.854 | **1.038** | 2.438 | 3.157 |
| `Text::Levenshtein` | 1.106 | 0.951 | **0.931** | 1.898 | 2.177 | 2.095 |
| `Text::UTF8` | 1.025 | 0.985 | **0.944** | 1.106 | 1.276 | 1.139 |
| `Text::AhoCorasick` | 1.608 | 1.587 | **1.579** | 1.580 | 1.988 | 2.141 |
| `Text::Diff` | **0.754** | 1.071 | 1.079 | 1.046 | 1.221 | 2.055 |
| `Text::Markdown` | 1.866 | 1.298 | **1.244** | 1.380 | 2.506 | 2.344 |
| `Text::Format` | **1.174** | 2.093 | 1.917 | 1.344 | 1.735 | 1.848 |
| `Parse::Lexer` | **0.837** | 1.054 | 1.123 | 0.874 | 1.470 | 1.095 |
| `Algo::Sudoku` | 1.729 | 1.382 | **1.093** | 1.561 | 1.775 | 1.545 |
| `Http::ParseRequests` | 1.276 | 1.258 | **1.176** | 1.299 | 1.758 | 2.111 |
| `Http::Router` | 1.490 | **1.085** | 1.261 | 1.534 | 1.839 | 1.418 |
| `Serialize::Varint` | 2.297 | **1.177** | 1.408 | 1.617 | 4.516 | 2.308 |
| `Serialize::MsgPack` | 1.863 | **1.347** | 1.364 | 1.691 | 1.669 | 1.856 |
| `Json::Requests` | 1.200 | **0.861** | 0.918 | 1.309 | 4.725 | 7.568 |
| `Log::Aggregate` | **1.202** | 1.787 | 1.791 | 1.928 | 2.862 | 2.015 |
| `CSV::GroupBy` | 0.782 | 0.825 | 0.861 | **0.774** | 1.557 | 0.835 |
| `Compress::LZ77` | 1.543 | **1.027** | 1.082 | 1.290 | 2.008 | 1.275 |
| `Store::LRUBig` | 1.481 | 1.371 | 1.359 | 1.229 | **0.985** | 1.247 |
| `Store::Sessions` | **1.523** | 1.986 | 2.021 | 1.760 | 2.190 | 1.729 |
| `Store::KVLog` | **1.109** | 2.519 | 2.515 | 1.209 | 1.346 | 1.603 |
| `Index::Inverted` | 1.676 | 1.786 | 1.807 | **1.416** | 1.642 | 1.902 |
| `Db::Query` | **1.576** | 3.126 | 3.109 | 1.742 | 1.938 | 1.752 |
| `Service::LargeHeap` | 4.802 | **1.998** | 3.093 | 3.524 | 5.804 | 6.391 |
| `Map::IntChurn` | **0.413** | 1.084 | 1.055 | 0.418 | 0.563 | 0.509 |
| `Sim::Particles` | 2.211 | **1.555** | 1.673 | 1.932 | 2.238 | 1.934 |
| `Sim::EventQueue` | 0.603 | **0.413** | 0.416 | 0.440 | 0.735 | 0.945 |
| `Interp::Bytecode` | **1.179** | 1.549 | 1.370 | 1.298 | 2.995 | 1.268 |
| `Interp::Lisp` | 3.201 | **1.878** | 1.967 | 2.859 | 2.380 | 3.338 |
| `Sim::ECS` | 2.952 | **2.131** | 2.451 | 2.887 | 4.067 | 3.583 |
| `Audio::Synth` | 2.114 | 1.593 | **1.506** | 1.695 | 2.247 | 2.280 |
| `Conc::WorkerPool` | **1.231** | 4.642 | 4.682 | 6.334 | 2.293 | 1.640 |
| `Conc::Pipeline` | 1.994 | 4.408 | 4.393 | 1.425 | **0.974** | 1.123 |
| `Conc::MapReduce` | 1.198 | 1.726 | 1.814 | **1.147** | 2.324 | 1.529 |
| `Conc::SharedMap` | 2.211 | 3.748 | 3.556 | 2.544 | **0.650** | 2.333 |

### Where Avant loses (second half)

Avant is the fastest of the six on 13 of 52 held-out tasks (median task 1.15× the best non-Avant, worst 3.40× behind). The worst by time multiplier (`Avant ÷ Best non-Avant`):

| Task | Avant (s) | Best Ref (s) | Multiplier | Delta (s) |
| --- | ---: | ---: | ---: | ---: |
| `Conc::SharedMap` | 2.211 | 0.650 (Crystal) | 3.40× | +1.561 |
| `Service::LargeHeap` | 4.802 | 1.998 (C (Clang)) | 2.40× | +2.804 |
| `Conc::Pipeline` | 1.994 | 0.974 (Crystal) | 2.05× | +1.020 |
| `Serialize::Varint` | 2.297 | 1.177 (C (Clang)) | 1.95× | +1.120 |
| `Geom::ConvexHull` | 1.690 | 0.966 (Rust) | 1.75× | +0.724 |
| `Struct::SkipList` | 2.056 | 1.183 (C (Clang)) | 1.74× | +0.873 |
| `Interp::Lisp` | 3.201 | 1.878 (C (Clang)) | 1.70× | +1.323 |
| `Graph::MST` | 1.707 | 1.038 (Rust) | 1.64× | +0.669 |

The worst by absolute time delta (`Avant − Best non-Avant`):

| Task | Avant (s) | Best Ref (s) | Delta (s) | Multiplier |
| --- | ---: | ---: | ---: | ---: |
| `Service::LargeHeap` | 4.802 | 1.998 (C (Clang)) | +2.804 | 2.40× |
| `Conc::SharedMap` | 2.211 | 0.650 (Crystal) | +1.561 | 3.40× |
| `Interp::Lisp` | 3.201 | 1.878 (C (Clang)) | +1.323 | 1.70× |
| `Serialize::Varint` | 2.297 | 1.177 (C (Clang)) | +1.120 | 1.95× |
| `Conc::Pipeline` | 1.994 | 0.974 (Crystal) | +1.020 | 2.05× |
| `Sort::Radix` | 2.870 | 1.979 (C (GCC)) | +0.891 | 1.45× |
| `Struct::SkipList` | 2.056 | 1.183 (C (Clang)) | +0.873 | 1.74× |
| `Sim::ECS` | 2.952 | 2.131 (C (Clang)) | +0.821 | 1.39× |

By peak memory (`ru_maxrss`): at or below the best on 3 of 52 tasks, the median task at 1.21×, 17 tasks more than 1.5× above. The worst by memory multiplier (`Avant RSS ÷ Best Ref RSS`):

| Task | Avant (MB, `ru_maxrss`) | Best Ref (MB) | Multiplier | Delta (MB) |
| --- | ---: | ---: | ---: | ---: |
| `Struct::SkipList` | 33.5 | 10.5 (C (GCC)) | 3.21× | +23.1 |
| `Interp::Lisp` | 11.9 | 4.2 (Rust) | 2.83× | +7.7 |
| `Text::Levenshtein` | 6.9 | 3.0 (C (Clang)) | 2.31× | +3.9 |
| `Sim::EventQueue` | 9.2 | 4.2 (C (Clang)) | 2.18× | +5.0 |
| `Struct::PersistentMap` | 16.7 | 8.1 (C (Clang)) | 2.06× | +8.6 |
| `Text::Markdown` | 24.4 | 12.1 (C (Clang)) | 2.01× | +12.3 |
| `Conc::Pipeline` | 4.6 | 2.4 (C (GCC)) | 1.91× | +2.2 |
| `Parse::Lexer` | 10.9 | 5.9 (C (Clang)) | 1.85× | +5.0 |

The worst by absolute memory delta (`Avant RSS − Best Ref RSS`):

| Task | Avant (MB, `ru_maxrss`) | Best Ref (MB) | Delta (MB) | Multiplier |
| --- | ---: | ---: | ---: | ---: |
| `Store::Sessions` | 124.0 | 74.9 (C (Clang)) | +49.1 | 1.66× |
| `Service::LargeHeap` | 223.8 | 191.5 (C (Clang)) | +32.3 | 1.17× |
| `Struct::SkipList` | 33.5 | 10.5 (C (GCC)) | +23.1 | 3.21× |
| `Serialize::MsgPack` | 55.9 | 35.6 (C (Clang)) | +20.2 | 1.57× |
| `Db::Query` | 58.0 | 38.2 (Rust) | +19.8 | 1.52× |
| `Index::Inverted` | 55.1 | 36.5 (Rust) | +18.5 | 1.51× |
| `Graph::MST` | 43.7 | 27.4 (Rust) | +16.2 | 1.59× |
| `Map::IntChurn` | 42.8 | 26.9 (Rust) | +15.9 | 1.59× |

## Compilation times

Measured on 2026-12-18 with Avant release 0.81.0 on the same server (AMD EPYC 7351P, boost off at 2.4 GHz, `mold` linker).

| Workload | Mode | Wall time (s) | Notes |
| --- | --- | ---: | --- |
| LangArena (50 tasks) | `--release --cpu=v3` | 16.381 | Sum of per-task median compile times (vs. 15.732 s in v0.79.0) |
| Second half (52 tasks + 1 twin) | `--release --cpu=v3` | 16.67 | Sequential compilation of all 53 programs (vs. 15.93 s in v0.79.0) |
| Self-host compiler (`C'`, debug) | `--debug` | 46.93 | Full compiler build by `B` (user 44.91 s, sys 4.84 s) |

## HTTP and WebSocket servers

The most basic server in each language: `GET /` answered with `hello` over keep-alive connections, each an optimized build, on the LangArena server (AMD EPYC 7351P, boost off at 2.4 GHz). Avant release 0.81.0 was measured on 2026-12-18 (median of 3 runs: Method A8 348,413–352,961 req/s, Method B 4,141,603–4,232,394 req/s, 0.0 bytes allocated per request, 0 collections); the other seven servers were measured in one session on 2026-12-02 (median of 3 runs). Each run is a fresh server, one checked request, a 2-second warm-up and the measured load; every server passed the same correctness checks first (pipelined and split requests, a client that closes without reading). Sources and script: `bench/http/`.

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

**Method.** No pipelining: `wrk -t8 -c256 -d10s --latency`. Pipelined: `wrk -t8 -c900 -d5 --timeout 8 -s pipe.lua -- 16`, 900 connections with 16 requests in every write, as Valk's published benchmark. The load generator runs on the same machine, and the servers use their default thread counts.

**The first column is not a ranking**: `wrk`'s eight threads use 7.5 to 8 of their 8 cores for every row from 320,000 requests a second up, so it shows that none of those six servers is the limit at 256 connections, and what each costs in memory. Pipelined, Avant answers the most requests at the least memory. hyper and fasthttp also send a `Date` header (121 and 139 bytes an answer against Avant's 84), Valk does not.

The WebSocket echo: messages per second over 8 connections for 10 seconds (Avant 0.81.0 on 2026-12-18, median of 5×5s runs after warm-up; other servers on 2026-12-02, median of 3 runs).

| Server | Messages per second | Peak memory |
| --- | ---: | ---: |
| Avant (`std.http`) | 79,792 | 4.5 MB |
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
- **What the references call**: `Json::ParseDom` and `ParseMapping` (pure-Avant `std.json` in Avant, yyjson in C, simdjson in C++, serde in Rust), `Base64::Encode` and `Decode` (pure-Avant `std.base64` in Avant, aklomp in C), `Template::Regex` and `Etc::LogParser` (in-compiler DFA/PikeVM scanner with PCRE2 fallback in Avant, PCRE2 in C, RE2 in C++, the `regex` crate in Rust). `Sort::Self` is each language's library sort, by the task's definition. In `CSV::Parse` Rust and C++ use CSV libraries; in `Json::Generate` C and C++ use JSON libraries, Avant its own buffer.
- **Scope.** All 50 tasks; `Etc::TextRaytracer` times its whole render.
- **Equivalent programs is the rule**: Avant's tasks follow the C and Rust references' algorithms and data widths; a row that does not is named above until rewritten.

## Garbage collector

Valk's garbage-collector benchmark suite, from [Valk](https://github.com/valk-lang/valk) 0.8.5 (`examples/bench/gc`, where it exists for Valk, Go, D and C#), with Avant, Crystal and Java ports; the programs, the runner and the full method are in `bench/valk-gc/` (its README). Seven scenarios, each isolating one cost of a collector, run in one process in upstream's order; each program prints each scenario's own time (`time_us`), and peak memory is GNU `time`'s `%M` of the process. One unmeasured warm-up round, then seven rounds; in each round every row runs once as a fresh process, the order rotating; every run's verification values checked. Avant release 0.81.0 measured on 2026-12-18 on the whole machine (other runtimes measured on 2026-12-02 on the same machine):

```
date: 2026-12-18 (Avant 0.81.0); 2026-12-02T10:32:41Z (reference runtimes)
kernel: Linux 7.3.4-zabbly+
cpu: AMD EPYC 7351P 16-Core Processor (32 threads)
governor: performance x32
memory: 128789 MB total, 125711 MB available
avant: release 0.81.0 (avant-c-release)
valk: valk-0.8.5
go: go version go1.26.0 linux/amd64 GOAMD64=v1
ldc2: LDC - the LLVM D compiler (1.41.0):   based on DMD v2.111.0 and LLVM 19.1.7 
dotnet: SDK 10.0.115, runtime 10.0.15
crystal: Crystal 1.21.1 [73ea5c2b1] (2026-09-26), LLVM 20.1.8
java: openjdk version "25.0.5.0.3" 2026-10-24
perf: perf version 7.0.14
rounds: 7 (after one unmeasured warm-up round), rotating order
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
| Avant `--release` (x86-64-v2, the compiler's default) | 38.7 (38.7–39.3) | 5.10 (5.09–5.27) | 206 (204–210) | 0.470 (0.460–0.488) | 16.9 (16.8–16.9) | 34.4 (34.2–35.6) | 140 (139–140) | 85.7 (85.5–85.7) |
| Avant `--release --cpu=v3` | 38.8 (37.9–40.4) | 5.10 (5.06–5.14) | 205 (204–221) | 0.465 (0.457–0.474) | 16.9 (16.8–16.9) | 34.3 (34.1–34.8) | 139 (139–198) | 85.7 (85.7–86.0) |
| Valk 0.8.5 `--release` | 39.9 (39.6–41.0) | 0.865 (0.841–0.903) | 171 (168–174) | 85.5 (84.8–85.8) | 21.1 (21.0–21.2) | 19.7 (19.1–20.6) | 110 (109–132) | 81.1 (81.1–81.2) |
| Go | 371 (367–373) | 16845 (16618–16972) | 272 (268–276) | 278 (13.8–329) | 16.9 (16.9–17.0) | 327 (318–331) | 801 (777–847) | 44.3 (43.0–44.8) |
| D (LDC `-O3 -release -boundscheck=off`) | 452 (449–453) | 5179 (5151–5383) | 462 (459–468) | 27.9 (27.7–28.2) | 23.6 (22.9–24.3) | 303 (300–305) | 794 (793–799) | 160.9 (160.9–161.2) |
| C# (.NET, tiered JIT) | 226 (221–227) | 9385 (9255–9525) | 591 (589–595) | 75.3 (73.2–79.6) | 32.6 (32.5–33.0) | 124 (123–127) | 408 (407–416) | 156.6 (156.0–156.9) |
| Crystal `--release` (new port) | 336 (316–340) | 3753 (3730–4210) | 326 (321–336) | 6.59 (6.33–7.60) | 26.6 (24.8–26.8) | 108 (99.6–110) | 284 (283–284) | 185.7 (185.2–185.7) |
| Java (G1, new port) | 147 (145–148) | 16088 (15816–16789) | 417 (379–447) | 20.8 (19.6–21.1) | 25.0 (25.0–25.1) | 119 (115–129) | 225 (216–246) | 254.6 (254.3–255.1) |

**Table 2.** Avant against Valk, scenario by scenario (Table 1's runs)

| Scenario | Avant row | Avant, ms | Valk, ms | Avant ÷ Valk (medians) | Verdict (all runs) |
| --- | --- | --- | --- | --- | --- |
| 1 short-lived | Avant `--release` | 38.7 (38.7–39.3) | 41.0 (39.6–41.1) | 0.95 | leads |
| 1 short-lived | Avant `--release --cpu=v3` | 38.8 (37.9–40.4) | 41.0 (39.6–41.1) | 0.95 | ranges overlap |
| 2 stable collects | Avant `--release` | 5.10 (5.09–5.27) | 0.884 (0.733–0.974) | 5.77 | trails |
| 2 stable collects | Avant `--release --cpu=v3` | 5.10 (5.06–5.14) | 0.884 (0.733–0.974) | 5.77 | trails |
| 3 build chain | Avant `--release` | 206 (204–210) | 172 (169–174) | 1.20 | trails |
| 3 build chain | Avant `--release --cpu=v3` | 205 (204–221) | 172 (169–174) | 1.20 | trails |
| 4 free chain | Avant `--release` | 0.470 (0.460–0.488) | 85.3 (84.2–85.8) | 0.01 | leads |
| 4 free chain | Avant `--release --cpu=v3` | 0.465 (0.457–0.474) | 85.3 (84.2–85.8) | 0.01 | leads |
| 5 mutate links | Avant `--release` | 16.9 (16.8–16.9) | 21.1 (21.1–21.1) | 0.80 | leads |
| 5 mutate links | Avant `--release --cpu=v3` | 16.9 (16.8–16.9) | 21.1 (21.1–21.1) | 0.80 | leads |
| 6 churn + live | Avant `--release` | 34.4 (34.2–35.6) | 19.8 (19.1–20.9) | 1.74 | trails |
| 6 churn + live | Avant `--release --cpu=v3` | 34.3 (34.1–34.8) | 19.8 (19.1–20.9) | 1.74 | trails |
| 7 tree churn | Avant `--release` | 140 (139–140) | 109 (108–109) | 1.29 | trails |
| 7 tree churn | Avant `--release --cpu=v3` | 139 (139–198) | 109 (108–109) | 1.28 | trails |

Peak RSS beside these times (one process runs the seven scenarios, so it has one peak; Table 1's runs, medians): Avant `--release` 85.7 MB (÷ Valk 1.06); Avant `--release --cpu=v3` 85.7 MB (÷ Valk 1.06); Valk 80.9 MB. Per scenario: Table 10.

A verdict is `leads` when Avant's slowest run is faster than Valk's fastest, `trails` when Avant's fastest is slower than Valk's slowest, `ranges overlap` otherwise.

**Table 3.** The labelled variants: `time_us` of each scenario, in ms, median (minimum–maximum), and the process's peak RSS; each variant under the row it is read against (Avant's headline `--release` and `--release --cpu=v3` rows are from v0.70.0; the remaining variant rows and Table 10's isolated breakdown are from the 2026-12-02 reference session)

| Row | 1 short-lived | 2 stable collects | 3 build chain | 4 free chain | 5 mutate links | 6 churn + live | 7 tree churn | Peak RSS, MB (the process) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Avant `--release` (x86-64-v2, the compiler's default) | 38.7 (38.7–39.3) | 5.10 (5.09–5.27) | 206 (204–210) | 0.470 (0.460–0.488) | 16.9 (16.8–16.9) | 34.4 (34.2–35.6) | 140 (139–140) | 85.7 (85.5–85.7) |
| Avant `--release --cpu=baseline` | 38.5 (38.0–39.7) | 5.08 (5.05–5.18) | 182 (182–184) | 0.468 (0.456–0.643) | 16.9 (16.9–17.0) | 34.4 (34.2–34.7) | 138 (137–198) | 85.8 (85.8–86.0) |
| Avant, young collections (not complete collections) | 39.6 (38.0–39.9) | 5.09 (5.07–5.95) | 184 (183–185) | 6.19 (6.10–6.80) | 16.9 (16.8–17.0) | 26.4 (26.2–26.6) | 143 (143–144) | 104.4 (104.3–104.6) |
| Avant `--release --cpu=v3` | 38.8 (37.9–40.4) | 5.10 (5.06–5.14) | 205 (204–221) | 0.465 (0.457–0.474) | 16.9 (16.8–16.9) | 34.3 (34.1–34.8) | 139 (139–198) | 85.7 (85.7–86.0) |
| Avant `--cpu=v3`, young collections (not complete) | 39.5 (38.3–39.8) | 5.40 (5.10–5.68) | 185 (182–185) | 7.02 (6.11–7.62) | 16.8 (16.8–16.9) | 26.4 (26.0–26.8) | 144 (144–183) | 104.4 (104.3–104.6) |
| Avant with hints (`gc.hold`, `gc.collect()`) | 38.4 (38.0–39.8) | 5.07 (5.05–5.14) | 265 (252–275) | 2.41 (2.37–2.52) | 17.0 (17.0–17.1) | 41.5 (40.9–41.9) | 118 (117–118) | 128.0 (127.8–128.0) |
| Avant `--cpu=v3` with hints | 38.3 (38.0–39.5) | 5.09 (5.06–5.19) | 266 (259–276) | 2.42 (2.37–2.44) | 17.0 (17.0–17.0) | 41.1 (40.9–41.5) | 118 (118–120) | 127.8 (127.8–128.0) |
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
| Avant `--release` (x86-64-v2, the compiler's default) | 7 | 0.522 (0.516–0.525) | 0.50 (0.50–0.51) | 85.7 (85.5–85.7) |
| Avant `--release --cpu=v3` | 7 | 0.524 (0.517–0.577) | 0.51 (0.50–0.56) | 85.7 (85.7–86.0) |
| Valk 0.8.5 `--release` | 7 | 0.535 (0.530–0.560) | 0.52 (0.51–0.54) | 81.1 (81.1–81.2) |
| Go | 7 | 19.090 (18.964–19.298) | 19.07 (18.95–19.27) | 44.3 (43.0–44.8) |
| D (LDC `-O3 -release -boundscheck=off`) | 7 | 7.432 (7.401–7.635) | 7.41 (7.38–7.62) | 160.9 (160.9–161.2) |
| C# (.NET, tiered JIT) | 7 | 11.110 (10.968–11.243) | 11.09 (10.95–11.22) | 156.6 (156.0–156.9) |
| Crystal `--release` (new port) | 7 | 5.015 (4.977–5.491) | 5.00 (4.96–5.47) | 185.7 (185.2–185.7) |
| Java (G1, new port) | 7 | 17.354 (17.050–18.010) | 17.34 (17.03–17.99) | 254.6 (254.3–255.1) |
| Avant `--release --cpu=baseline` | 7 | 0.497 (0.494–0.557) | 0.48 (0.48–0.54) | 85.8 (85.8–86.0) |
| Avant, young collections (not complete collections) | 7 | 0.542 (0.541–0.545) | 0.52 (0.52–0.53) | 104.4 (104.3–104.6) |
| Avant `--cpu=v3`, young collections (not complete) | 7 | 0.547 (0.538–0.577) | 0.53 (0.52–0.56) | 104.4 (104.3–104.6) |
| Avant with hints (`gc.hold`, `gc.collect()`) | 7 | 0.622 (0.604–0.628) | 0.60 (0.59–0.61) | 128.0 (127.8–128.0) |
| Avant `--cpu=v3` with hints | 7 | 0.622 (0.610–0.638) | 0.60 (0.59–0.61) | 127.8 (127.8–128.0) |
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
| Avant `--release` (x86-64-v2, the compiler's default) | 38.8 (37.3–41.0) · 2.9 MB | 1.18 (1.16–1.20) · 12.4 MB | 192 (189–197) · 85.7 MB | 0.506 (0.488–0.603) · 85.9 MB | 16.9 (16.9–16.9) · 5.9 MB | 23.1 (22.3–34.6) · 16.7 MB | 139 (139–142) · 6.9 MB | 23.1 (22.9–23.2) · 7.7 MB |
| Avant `--release --cpu=v3` | 38.8 (37.3–41.0) · 2.9 MB | 1.19 (1.17–1.22) · 12.4 MB | 190 (189–194) · 85.7 MB | 0.493 (0.484–0.538) · 85.9 MB | 16.9 (16.9–17.0) · 5.9 MB | 23.1 (22.9–23.2) · 16.9 MB | 138 (137–199) · 6.9 MB | 23.1 (22.9–23.2) · 7.7 MB |
| Valk 0.8.5 `--release` | 40.7 (40.0–41.0) · 4.2 MB | 0.932 (0.889–1.04) · 9.9 MB | 156 (154–164) · 80.9 MB | 84.7 (84.1–84.9) · 81.2 MB | 21.2 (21.1–21.3) · 5.1 MB | 20.3 (19.9–20.9) · 11.7 MB | 101 (100–123) · 2.9 MB | 315 (315–315) · 7.7 MB |
| Go | 373 (370–381) · 7.6 MB | 16764 (16650–16893) · 7.4 MB | 394 (384–409) · 43.1 MB | 92.7 (59.0–116) · 43.9 MB | 16.9 (16.8–16.9) · 4.6 MB | 462 (451–486) · 14.4 MB | 835 (686–863) · 8.3 MB | 19.1 (18.9–21.6) · 4.6 MB |
| D (LDC `-O3 -release -boundscheck=off`) | 458 (450–473) · 4.2 MB | 5205 (5095–12630) · 19.2 MB | 539 (532–545) · 159.2 MB | 29.2 (28.4–36.6) · 161.2 MB | 22.1 (19.7–23.0) · 9.7 MB | 337 (335–342) · 39.2 MB | 732 (721–739) · 8.4 MB | 26.6 (25.1–28.0) · 9.7 MB |
| C# (.NET, tiered JIT) | 223 (218–226) · 39.9 MB | 9128 (9093–9226) · 45.1 MB | 551 (547–562) · 151.3 MB | 40.7 (37.2–41.5) · 151.1 MB | 37.9 (37.5–38.2) · 43.9 MB | 150 (148–151) · 54.2 MB | 390 (377–396) · 38.9 MB | 70.5 (70.4–70.7) · 43.9 MB |
| Crystal `--release` (new port) | 342 (327–345) · 3.9 MB | 3725 (3697–4182) · 19.2 MB | 351 (344–355) · 168.4 MB | 7.59 (6.61–326) · 168.2 MB | 28.3 (25.5–28.9) · 9.7 MB | 176 (173–178) · 37.4 MB | 553 (527–559) · 4.4 MB | 29.1 (28.0–29.8) · 9.6 MB |
| Java (G1, new port) | 147 (145–149) · 176.5 MB | 15869 (15657–15975) · 101.0 MB | 100 (99.1–102) · 123.3 MB | 28.4 (27.5–28.7) · 156.4 MB | 26.1 (25.6–26.5) · 85.9 MB | 135 (133–137) · 115.6 MB | 347 (341–354) · 287.3 MB | 29.5 (29.3–31.3) · 86.1 MB |

**Table 6.** Scenario-isolated builds: peak RSS of the process that ran the scenario, MB, median (minimum–maximum). Scenario 4's process also ran scenario 3

| Row | 1 short-lived | 2 stable collects | 3 build chain | 4 free chain | 5 mutate links | 6 churn + live | 7 tree churn | 8 reverse links (added) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Avant `--release` (x86-64-v2, the compiler's default) | 2.9 (2.9–3.0) | 12.4 (12.4–12.5) | 85.7 (85.7–85.7) | 85.9 (85.9–85.9) | 5.9 (5.9–6.0) | 16.7 (16.7–16.7) | 6.9 (6.9–7.0) | 7.7 (7.7–7.7) |
| Avant `--release --cpu=v3` | 2.9 (2.9–3.0) | 12.4 (12.4–12.5) | 85.7 (85.7–85.7) | 85.9 (85.9–86.0) | 5.9 (5.9–5.9) | 16.9 (16.7–17.0) | 6.9 (6.9–6.9) | 7.7 (7.7–7.7) |
| Valk 0.8.5 `--release` | 4.2 (4.1–4.2) | 9.9 (9.9–9.9) | 80.9 (80.9–80.9) | 81.2 (81.1–81.2) | 5.1 (5.1–5.2) | 11.7 (11.6–11.7) | 2.9 (2.9–2.9) | 7.7 (7.6–7.7) |
| Go | 7.6 (6.9–7.8) | 7.4 (6.9–8.6) | 43.1 (42.6–43.1) | 43.9 (43.4–44.1) | 4.6 (4.4–4.6) | 14.4 (14.4–14.8) | 8.3 (7.9–8.6) | 4.6 (4.4–4.6) |
| D (LDC `-O3 -release -boundscheck=off`) | 4.2 (4.1–4.4) | 19.2 (19.0–19.4) | 159.2 (159.2–159.3) | 161.2 (161.1–161.3) | 9.7 (9.4–9.7) | 39.2 (39.2–39.5) | 8.4 (8.0–8.5) | 9.7 (9.4–9.7) |
| C# (.NET, tiered JIT) | 39.9 (39.7–40.0) | 45.1 (44.4–45.6) | 151.3 (150.9–151.5) | 151.1 (150.6–151.4) | 43.9 (43.5–44.1) | 54.2 (53.8–54.5) | 38.9 (38.5–39.1) | 43.9 (43.7–44.4) |
| Crystal `--release` (new port) | 3.9 (3.7–4.0) | 19.2 (18.9–19.4) | 168.4 (168.2–168.4) | 168.2 (168.0–168.4) | 9.7 (9.4–9.9) | 37.4 (37.0–37.5) | 4.4 (4.4–4.5) | 9.6 (9.5–10.0) |
| Java (G1, new port) | 176.5 (176.4–177.2) | 101.0 (100.5–101.4) | 123.3 (123.0–123.5) | 156.4 (155.9–157.1) | 85.9 (85.2–86.3) | 115.6 (115.0–115.9) | 287.3 (286.4–287.7) | 86.1 (85.3–86.6) |

**Table 10.** The scoreboard, isolated (Table 5's runs): Avant against Valk and Go, time and peak RSS per scenario

| Scenario | Avant, ms | Avant, MB | Valk, ms | Valk, MB | Go, ms | Go, MB | ÷ Valk, time | ÷ Valk, memory | against Valk (all runs) | ÷ Go, time | ÷ Go, memory | against Go (all runs) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1 short-lived | 39.0 (39.0–41.8) | 3.4 (3.4–3.6) | 40.7 (40.0–41.0) | 4.2 (4.1–4.2) | 373 (370–381) | 7.6 (6.9–7.8) | 0.96 | 0.82 | ranges overlap | 0.10 | 0.45 | leads |
| 2 stable collects | 1.14 (1.12–1.19) | 12.2 (12.1–12.4) | 0.932 (0.889–1.04) | 9.9 (9.9–9.9) | 16764 (16650–16893) | 7.4 (6.9–8.6) | 1.22 | 1.23 | trails | 0.00 | 1.65 | leads |
| 3 build chain | 187 (184–190) | 85.4 (85.4–85.6) | 156 (154–164) | 80.9 (80.9–80.9) | 394 (384–409) | 43.1 (42.6–43.1) | 1.20 | 1.06 | trails | 0.47 | 1.98 | leads |
| 4 free chain | 0.524 (0.509–0.564) | 85.7 (85.6–85.9) | 84.7 (84.1–84.9) | 81.2 (81.1–81.2) | 92.7 (59.0–116) | 43.9 (43.4–44.1) | 0.01 | 1.06 | leads | 0.01 | 1.95 | leads |
| 5 mutate links | 16.9 (16.8–16.9) | 5.9 (5.9–6.1) | 21.2 (21.1–21.3) | 5.1 (5.1–5.2) | 16.9 (16.8–16.9) | 4.6 (4.4–4.6) | 0.80 | 1.16 | leads | 1.00 | 1.28 | ranges overlap |
| 6 churn + live | 26.8 (26.6–27.2) | 20.4 (20.4–20.4) | 20.3 (19.9–20.9) | 11.7 (11.6–11.7) | 462 (451–486) | 14.4 (14.4–14.8) | 1.32 | 1.75 | trails | 0.06 | 1.42 | leads |
| 7 tree churn | 138 (138–144) | 6.9 (6.4–6.9) | 101 (100–123) | 2.9 (2.9–2.9) | 835 (686–863) | 8.3 (7.9–8.6) | 1.37 | 2.38 | trails | 0.17 | 0.83 | leads |
| 8 reverse links (added) | 23.3 (23.1–23.3) | 7.6 (7.6–7.7) | 315 (315–315) | 7.7 (7.6–7.7) | 19.1 (18.9–21.6) | 4.6 (4.4–4.6) | 0.07 | 0.99 | leads | 1.22 | 1.65 | trails |

Avant is the `--release` row. Memory is the peak RSS of the process that ran the scenario (scenario 4's also ran 3). The verdicts are Table 2's, on time.

## Standard library (SQLite and TLS)

Two cross-language micro-suites (`bench/sqlite/run.sh` and `bench/tls/run.sh`) measure Avant's `std.sqlite` and `std.tls` bindings against equivalent implementations in C, Rust, Go and Crystal on the same machine (AMD EPYC 7351P, 2.4 GHz, boost off). Toolchains: Avant 0.81.0 (`--release --cpu=v3`, 2026-12-18 release run), Clang 21.1.8 (`-O3 -march=x86-64-v3`), rustc 1.93.1 (`-C opt-level=3 -C target-cpu=x86-64-v3`), Go 1.26.0, Crystal 1.21.1 (`--release --no-debug --mcpu=x86-64-v3`), OpenSSL 3.5.5 (reference rows: median (minimum–maximum) of 5 runs measured 2026-12-03).

As with the library-backed rows of LangArena ([Reading these numbers](#reading-these-numbers)), most of the CPU time in both suites is spent inside SQLite or OpenSSL (or Go's `crypto/tls`). These tables measure how much overhead each language's binding, FFI transitions, blocking-call safepoints, and string/byte wrappers add on top of the underlying engine.

### std.sqlite

Every language links the same vendored SQLite 3.54.1 amalgamation (`runtime/build/sqlite3_amalg.o`, compiled with `-O3`) and produces the exact same checksum (`9581478676`) over five phases: 100,000 parameterized inserts in one transaction (`bulk`), 50,000 indexed point lookups (`lookup`), a 50,000-row range scan reading text, float, and blob columns (`scan`), 10,000 updates plus a rolled-back transaction (`upd`), and 2,000 inserts into a file-backed WAL database (`wal`). Time in ms, peak memory from `/usr/bin/time` (`ru_maxrss`); lower is better.

| Language | Total (ms) | Bulk (ms) | Lookup (ms) | Scan (ms) | Update (ms) | WAL (ms) | Peak RSS (MB) | × C |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| C (Clang) | **315** (312–316) | 155 (153–156) | **75** (74–76) | **42** (42–43) | **26** (26–27) | **14** (14–14) | **10.2** (10.1–10.2) | 1.00× |
| Rust | 335 (335–336) | **153** (152–153) | 85 (84–86) | 55 (55–55) | **26** (26–26) | **14** (14–14) | 10.5 (10.4–10.5) | 1.06× |
| Avant (`std.sqlite`) | 349 | 159 | 88 | 56 | 29 | 15 | 10.9 | 1.11× |
| Crystal | 376 (375–378) | 185 (183–186) | 88 (88–89) | 58 (57–59) | 27 (27–28) | 16 (15–16) | 11.5 (11.3–11.8) | 1.19× |
| Go (CGO) | 668 (666–676) | 280 (280–284) | 156 (156–158) | 162 (162–163) | 38 (38–41) | 28 (28–35) | 16.5 (16.0–16.5) | 2.12× |

Avant runs every SQLite call that can touch disk or locks (`open`, `exec`, `prepare`, `step`, `reset`, `close`) in blocking mode so concurrent tasks and GC safepoints never stall; across ~200,000 FFI calls that adds ~33 ms over raw C (+10%, within 4% of Rust) and avoids CGO's per-call boundary cost (Go is 2.12× C).

### std.tls

Avant, C, Rust and Crystal link the system OpenSSL 3.5.5 (`-lssl -lcrypto`); Go uses its pure-Go `crypto/tls` standard library. Each binary runs a self-contained loopback server and client over three phases using a freshly generated 2048-bit RSA certificate: 128 MiB bulk streaming transfer (`bulk`), 200 sequential TLS handshakes (`hs`), and 5,000 × 64-byte request/response echo round-trips (`echo`). Time in ms, peak memory from `/usr/bin/time` (`ru_maxrss`); lower is better.

| Language | Total (ms) | 128 MiB bulk (ms) | 200 handshakes (ms) | 5,000 × 64 B echo (ms) | Peak RSS (MB) | × C |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Avant (`std.tls`) | 1111 | 192 | 646 | 265 | 9.7 | 1.02× |
| C (Clang) | 1071 (1061–1102) | 210 (209–235) | 633 (629–647) | 215 (213–230) | **8.2** (7.9–8.3) | 1.00× |
| Rust | 1071 (1043–1108) | 211 (147–257) | **632** (630–674) | 215 (213–228) | 8.8 (8.5–8.9) | 1.00× |
| Go (`crypto/tls`) | 1105 (1089–1122) | **181** (171–200) | 764 (760–767) | **154** (154–159) | 12.3 (11.7–12.6) | 1.03× |
| Crystal | 3230 (3211–3245) | 270 (268–278) | 2738 (2721–2743) | 205 (203–206) | 22.3 (22.2–31.4) | 3.02× |

Avant, C and Rust all sit within noise of one another (~1,071–1,095 ms total, 631–633 ms for 200 RSA-2048 handshakes); Avant's `Conn.read_into(buf)` avoids per-read GC `Bytes` allocations in bulk streaming. Go's `crypto/tls` leads on bulk throughput (181 ms) and small-packet echo (154 ms, no C boundary) while trailing OpenSSL on RSA handshakes (764 ms vs 631 ms). Crystal's `OpenSSL::SSL::Socket` spends 2,738 ms in the 200-handshake phase (creating a fresh SSL context/socket wrapper per connection).

## Real World (outcome-first suite)

An outcome-first 5-language benchmark suite (`bench/real-world/`) measured on 2026-12-18 with Avant 0.81.0 (`--release --cpu=v3`, pure-Avant stdlib) against each reference language's fastest idiomatic production libraries (median of 3 rounds, all 7 deterministic checksums and all 5 HTTP APIs verified). WebSocket server conformance (Autobahn|Testsuite v25.10.1, `AUTOBAHN_ALL=1 sh tools/autobahn.sh`): **517/517 passed** (`OK=512`, `NON-STRICT=2`, `INFORMATIONAL=3`, `FAILED=0`, including `216/216 OK` on RFC 7692 `permessage-deflate` sections `12.*` and `13.*`).

**Real World: Compute & Compression Wall Time (ms, median of 3 rounds, x86-64-v3)**

| Workload | Avant | C | Rust | Go | Crystal | Avant / Fastest |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `json_ingest` | 38 | 47 | 29 | 72 | 133 | 1.31× |
| `gzip_seq_comp` | 100 | 151 | 149 | 80 | 245 | 1.25× |
| `gzip_seq_decomp` | 30 | 18 | 16 | 66 | 44 | 1.88× |
| `gzip_par_comp` | 31 | 27 | 20 | 23 | — | 1.55× |
| `deflate_sync_comp` | 372 | 486 | 313 | 234 | 605 | 1.59× |
| `deflate_sync_decomp` | 80 | 67 | 40 | 150 | 131 | 2.00× |
| `lz4_comp` | 32 | 20 | 22 | 38 | 17 | 1.88× |
| `lz4_decomp` | 12 | 14 | 14 | 15 | 4 | 3.00× |
| `log_etl` | 98 | 69 | 27 | 73 | 276 | 3.63× |
| `parallel_crc` | 3 | 3 | 5 | 2 | 5 | 1.50× |

**Real World: Peak RSS (MB, median of 3 rounds)**

| Workload | Avant | C | Rust | Go | Crystal | Avant / Lowest RSS |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `json_ingest` | 21.4 | 36.2 | 13.4 | 23.1 | 19.4 | 1.60× |
| `gzip_seq_comp` | 32.0 | 33.8 | 29.9 | 48.6 | 39.4 | 1.07× |
| `gzip_seq_decomp` | 32.0 | 33.8 | 29.9 | 48.6 | 39.4 | 1.07× |
| `gzip_par_comp` | 44.4 | 10.4 | 35.7 | 64.6 | — | 4.27× |
| `deflate_sync_comp` | 3.4 | 6.6 | 2.9 | 8.5 | 9.3 | 1.18× |
| `deflate_sync_decomp` | 3.4 | 6.6 | 2.9 | 8.5 | 9.3 | 1.18× |
| `lz4_comp` | 28.7 | 35.1 | 30.9 | 32.4 | 46.7 | 1.00× |
| `lz4_decomp` | 28.7 | 35.1 | 30.9 | 32.4 | 46.7 | 1.00× |
| `log_etl` | 49.6 | 29.7 | 25.9 | 38.6 | 41.1 | 1.91× |
| `parallel_crc` | 101.1 | 52.7 | 51.4 | 52.6 | 54.6 | 1.97× |

**Real World: HTTP JSON Routing API (`GET /users/42`, `wrk -t4 -c128 -d5s`)**

| Language | Stack | Req/s | Peak RSS (MB) | vs Best |
| --- | --- | ---: | ---: | ---: |
| `avant` | Avant (stdlib, pure) | 185,218 | 6.5 | 0.89× |
| `c` | C (yyjson/libdeflate/lz4/pigz/epoll) | 207,367 | 2.1 | 1.00× |
| `rust` | Rust (serde_json/libdeflater/zlib-rs/lz4_flex/rayon/hyper) | 207,654 | 8.0 | 1.00× |
| `go` | Go (go-json/klauspost/pgzip/pierrec/fasthttp) | 164,102 | 24.9 | 0.79× |
| `crystal` | Crystal (stdlib + liblz4 FFI, -Dpreview_mt) | 3,107 | 20.4 | 0.01× |

**Real World: Operational Footprint**

| Language | CLI Binary (KB) | Server Binary (KB) | CLI Compile (s) | Cold RSS (MB) |
| --- | ---: | ---: | ---: | ---: |
| `avant` | 986 | 1,020 | 5.32 | 2.4 |
| `c` | 34 | 20 | 0.54 | 3.8 |
| `rust` | 1,021 | 1,056 | 27.14 | 2.4 |
| `go` | 4,754 | 9,625 | 0.44 | 2.9 |
| `crystal` | 1,981 | 3,397 | 2.96 | 5.6 |

## Core Internals

Focused 5-language micro-benchmarks (`bench/internals/`, 28 cases across `Hash`, `String`, `Array`, and `Buf`, median of 3 rounds, x86-64-v3) isolating core runtime primitives.

**Core Internals: Wall Time (ms, median of 3 rounds, x86-64-v3)**

| Case | Avant | C (Clang) | Rust | Go | Crystal | Avant / Fastest |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `hash_int_insert` | 24 | 37 | 23 | 34 | 26 | 1.04× |
| `hash_int_hit` | 52 | 15 | 73 | 57 | 81 | 3.47× |
| `hash_int_miss` | 49 | 15 | 71 | 92 | 72 | 3.27× |
| `hash_int_update` | 56 | 27 | 82 | 88 | 104 | 2.07× |
| `hash_int_churn` | 58 | 43 | 52 | 71 | 47 | 1.35× |
| `hash_int_iter` | 51 | 61 | 45 | 320 | 16 | 3.19× |
| `hash_str_short_insert` | 24 | 24 | 15 | 20 | 12 | 2.00× |
| `hash_str_short_hit` | 50 | 73 | 67 | 53 | 66 | 1.00× |
| `hash_str_long_hit` | 37 | 107 | 52 | 28 | 37 | 1.32× |
| `str_find` | 42 | 69 | 292 | 96 | 4250 | 1.00× |
| `str_split` | 20 | 15 | 50 | 49 | 139 | 1.33× |
| `str_replace` | 60 | 59 | 126 | 298 | 275 | 1.02× |
| `str_trim` | 47 | 0 | 57 | 29 | 154 | 47.00× |
| `str_lower` | 7 | 5 | 8 | 223 | 41 | 1.40× |
| `str_join` | 19 | 14 | 20 | 65 | 47 | 1.36× |
| `str_starts_ends` | 13 | 3 | 12 | 5 | 6 | 4.33× |
| `arr_push_grow` | 43 | 12 | 33 | 324 | 102 | 3.58× |
| `arr_push_res` | 39 | 11 | 33 | 36 | 83 | 3.55× |
| `arr_sort_rand` | 73 | 165 | 61 | 424 | 95 | 1.20× |
| `arr_sort_sorted` | 3 | 197 | 2 | 35 | 59 | 1.50× |
| `arr_sort_rev` | 8 | 250 | 32 | 362 | 75 | 1.00× |
| `arr_sort_few` | 7 | 156 | 50 | 153 | 53 | 1.00× |
| `arr_sum` | 17 | 17 | 16 | 56 | 16 | 1.06× |
| `arr_reverse` | 28 | 26 | 26 | 54 | 347 | 1.08× |
| `buf_push_byte` | 8 | 0 | 18 | 15 | 78 | 8.00× |
| `buf_push_str` | 11 | 2 | 11 | 52 | 55 | 5.50× |
| `buf_fmt_i64` | 31 | 83 | 45 | 62 | 56 | 1.00× |
| `buf_fmt_f64` | 31 | 304 | 82 | 81 | 71 | 1.00× |

**Core Internals: Peak RSS (MB, median of 3 rounds)**

| Case | Avant | C (Clang) | Rust | Go | Crystal | Avant / Lowest RSS |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `hash_int_insert` | 10.7 | 19.6 | 8.8 | 8.8 | 16.4 | 1.21× |
| `hash_int_hit` | 6.4 | 10.6 | 5.5 | 5.8 | 9.7 | 1.16× |
| `hash_int_miss` | 6.4 | 10.6 | 5.5 | 5.8 | 9.5 | 1.16× |
| `hash_int_update` | 6.4 | 10.6 | 5.5 | 5.8 | 9.4 | 1.16× |
| `hash_int_churn` | 11.8 | 13.7 | 8.8 | 8.3 | 17.2 | 1.41× |
| `hash_int_iter` | 6.4 | 10.6 | 5.5 | 5.8 | 9.5 | 1.16× |
| `hash_str_short_insert` | 17.6 | 19.9 | 12.4 | 11.1 | 15.2 | 1.59× |
| `hash_str_short_hit` | 10.2 | 10.6 | 7.4 | 7.1 | 9.4 | 1.44× |
| `hash_str_long_hit` | 6.4 | 5.6 | 7.7 | 6.1 | 7.9 | 1.15× |
| `str_find` | 2.4 | 1.6 | 2.2 | 2.1 | 3.2 | 1.50× |
| `str_split` | 2.7 | 1.6 | 2.2 | 7.3 | 3.9 | 1.66× |
| `str_replace` | 2.7 | 1.6 | 2.2 | 7.6 | 4.5 | 1.66× |
| `str_trim` | 2.7 | 1.6 | 2.2 | 2.1 | 3.9 | 1.66× |
| `str_lower` | 2.7 | 1.6 | 2.2 | 7.3 | 3.7 | 1.66× |
| `str_join` | 2.7 | 1.6 | 2.2 | 7.1 | 3.9 | 1.66× |
| `str_starts_ends` | 2.2 | 1.6 | 2.2 | 2.1 | 3.2 | 1.34× |
| `arr_push_grow` | 8.4 | 3.1 | 3.9 | 13.1 | 13.2 | 2.72× |
| `arr_push_res` | 7.4 | 3.2 | 3.8 | 8.8 | 8.2 | 2.32× |
| `arr_sort_rand` | 4.4 | 4.0 | 4.6 | 7.3 | 7.7 | 1.11× |
| `arr_sort_sorted` | 3.4 | 3.5 | 2.9 | 2.8 | 3.9 | 1.21× |
| `arr_sort_rev` | 4.9 | 4.0 | 3.8 | 8.1 | 7.9 | 1.28× |
| `arr_sort_few` | 4.9 | 3.7 | 4.6 | 8.0 | 7.7 | 1.32× |
| `arr_sum` | 4.1 | 3.1 | 3.6 | 3.6 | 4.7 | 1.32× |
| `arr_reverse` | 4.2 | 3.1 | 3.7 | 3.6 | 4.7 | 1.34× |
| `buf_push_byte` | 2.9 | 1.9 | 2.4 | 6.1 | 4.5 | 1.57× |
| `buf_push_str` | 2.9 | 1.9 | 2.4 | 7.8 | 4.2 | 1.57× |
| `buf_fmt_i64` | 3.2 | 2.4 | 2.9 | 8.0 | 7.2 | 1.34× |
| `buf_fmt_f64` | 3.2 | 2.6 | 2.9 | 8.2 | 7.2 | 1.21× |
