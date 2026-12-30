# Avant Language changelog

## 0.89.0 - 2026-12-30

### Added

* **Mutation testing annotations & project policy (`compiler/test_cmd.av`, `compiler/manifest.av`):**
  * Added operator-scoped source annotations `// mutate:equivalent(<from> -> <to>): <reason>` (still executed and rejected if killed by tests) and `// mutate:ignore(<from> -> <to>): <reason>` (skipped and tracked separately), supporting stacked comments directly above a statement as well as trailing inline comments.
  * Added stale-annotation detection, malformed/blanket-annotation rejection, `--mutate-strict` (audits raw unadjusted score), `--mutate-max-ignored N`, and `[mutate]` project defaults (`min`, `max_ignored`, `filter`) in `avant.toml`.
* **Inline `else` guards in call arguments (`compiler/parser.av`):** `else e { ... }` and `else _ { ... }` (both diverging and fallback-value forms) are now accepted directly inside function/method call argument lists (`foo(bar() else _ { return })`).
* **Actionable `pkg-config` diagnostics (`compiler/pipeline.av`):** when `[c] pkg = [...]` fails to resolve a package, the compiler now prints a hint pointing developers to install the corresponding system development package or set `PKG_CONFIG_PATH`.

### Fixed

* **Orphaned child/mutant processes on abrupt parent termination (`runtime/avant_io.c`):** set Linux `PR_SET_PDEATHSIG(SIGKILL)` with a `getppid()` race check in spawned test/mutant job children and ensured `out_fail()` tears down active child jobs before `_exit(1)`, preventing infinite-loop mutants from surviving at 100% CPU when `avant test --mutate` is killed or hits `EPIPE`.
* **Accurate executable-line LCOV for unimported files (`compiler/cov_report.av`):** replaced the raw non-blank line heuristic for unimported `.av` files with an AST walk over function entries and non-synthetic statements so `DA:<line>,0` entries match LLVM-instrumented executable lines without flagging closing braces `}`, struct/type definitions, or multi-line signatures.
* **Debug-build stack usage on deeply nested calls (`compiler/checker.av`, `compiler/checker/facts.av`, `compiler/checker/lambda.av`):** extracted `check_embed_call` and `check_buf_new_call` out of `check_call_parts`, added a fast-path guard to `dispatch_deferred_q`, and converted `cap_collect_assigned_expr` to an iterative worklist so 990-level nested call trees compile cleanly within the default 8 MiB main-thread stack under `--debug`.

## 0.88.0 - 2026-12-29

### Added

* **`Float64.round_even()` (`compiler/type.av`, `compiler/mir/`, `compiler/llvm/emit.av`):** IEEE-754 half-to-even (banker's) rounding lowered directly to `@llvm.roundeven.f64` (SSE4.1 `roundsd` on `--cpu=v2+`, C23 `libm` `roundeven` on `--cpu=baseline`).
* **`std.http.encode_component(text)` (`lib/std/http.av`):** RFC 3986 §2.3 percent-encoder with a zero-allocation unreserved fast path, symmetric with `http.decode_component`.
* **Streaming child processes (`std.process`, `runtime/avant_sys.c`, `runtime/avant_io.c`):** added `process.start(path, args)` and `process.Child` (`path`, `pid`, `read_line`, `wait`, `scoped`) with detached per-child `g_waits[]` slots so concurrent children do not collide on `t_wait_slot`.
* **Interactive password input (`std.io`, `runtime/avant_sys.c`):** added `io.read_password(prompt = "")` with mutex-serialized TTY `ECHO` disabling and verification, `SIGINT`/`SIGTERM`/`SIGHUP`/`SIGQUIT` terminal restoration (preserving `SIG_IGN`), direct `STDIN_FILENO` reads into wiped buffers, and plain-line piped stdin support.
* **Regular-file predicates (`std.fs`, `runtime/avant_sys.c`):** added `fs.is_file(path)` and `fs.try_is_file(path)` by extending `avant_sys_is_dir` (`S_ISREG` → `3`).
* **Compile-time file embedding (`compiler/checker.av`, `compiler/mir/lower_str.av`, `compiler/source.av`):** added `embed_bytes("path")` and `embed_string("path")`, resolving regular files relative to the calling source file at check time, validating RFC 3629 UTF-8 for `embed_string`, rejecting non-regular files (e.g. `/dev/zero`, FIFOs), and lowering directly to zero-allocation `.rodata` constants.

## 0.87.1 - 2026-12-28

### Fixed

* **Ubuntu 24.04 / glibc <= 2.38 portability for `std.tls` (`runtime/avant_ssl.c`):** replaced `inet_pton()` with OpenSSL's `a2i_IPADDRESS()` so fortified release builds on newer glibc do not emit `__inet_pton_chk@GLIBC_2.41` into `avant_ssl.o`.
* **Release glibc-floor & smoke-test coverage (`tools/package.sh`, `tools/smoke.sh`):** added `std.tls`, `std.crypto`, `std.digest`, `std.net`, and `std.sqlite` to the release glibc-floor & ISA check program (`tools/package.sh`) and added a `std.tls` + `std.crypto` smoke check (`tools/smoke.sh`) so on-demand runtime objects are always link-tested against the `GLIBC_<=2.38` floor and on `ubuntu-24.04` before publishing.

## 0.87.0 - 2026-12-26

### Added

* **Extended cryptography (`std.digest`, `std.crypto`, `runtime/avant_crypto.c`, `runtime/avant_digest.c`):**
  * `digest.sha1` / `digest.sha1_hex` and `crypto.hmac_sha1` / `crypto.hmac_sha1_hex` with runtime-dispatched x86-64 SHA-NI acceleration (2,245.6 MB/s on 1 MiB SHA-1, 4.72M ops/s on 8-byte HMAC-SHA1) and portable scalar fallback (`AVANT_DIGEST_PORTABLE=1`).
  * `crypto.aes_256_cbc_encrypt` / `aes_256_cbc_decrypt` and `crypto.aes_256_gcm_encrypt` / `aes_256_gcm_decrypt` backed by OpenSSL 3 EVP (pre-fetched ciphers, per-thread `EVP_CIPHER_CTX` pooling with LIFO `atexit` cleanup, zero-copy `AVANT_GC_SCOPE` output, and `explicit_bzero` secret wiping).
  * `crypto.ecdsa_p256_verify_spki` enforcing P-256 (`prime256v1`) and strict canonical DER round-trip verification on both SPKI public keys and ECDSA signatures.
  * `crypto.bcrypt_hash` / `crypto.bcrypt_verify` (`$2a$`, `$2b$`, `$2y$`, OpenBSD `crypt_blowfish` L1-resident layout, 72-byte / NUL truncation, constant-time verification, GC-safe native execution).
* **mTLS client certificates & server client-CA enforcement (`std.tls`, `runtime/avant_ssl.c`):** optional `client_cert:` / `client_key:` on `tls.connect` and `Conn.starttls`, optional `client_ca:` on `tls.listen` (populating `SSL_CTX_set_client_CA_list` and enforcing `SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT`), plus a non-blocking PEM password callback.
* **System hostname (`std.net`, `runtime/avant_net.c`):** added `net.hostname()` wrapping POSIX `gethostname` with `"localhost"` fallback.

### Changed

* Linker flag emission (`compiler/pipeline.av`): `std.crypto` links `avant_crypto.o` and `-lcrypto` on demand; `-lssl` is always emitted before `-lcrypto` and deduplicated.

## 0.86.1 - 2026-12-25

### Fixed

* **Chaos stack-limit parity (`tools/chaos.sh`):** added `stack_of()` (`8192` KiB for stack-overflow golden fixtures, matching `tools/run-goldens.sh`) with a guarded `ulimit -s` pre-check so `stack_overflow_task.av` matches its `8 MiB` golden deterministically on 16 MiB CI runners.
* **Checker refusal test coverage (`tests/refusals/`):** added 8 targeted refusal tests (`ck_array_starting_with_nil.av`, `ck_switch_arm_binds_receiver.av`, `lambda_param_named_receiver.av`, `lambda_generic_deferred_arg_mismatch.av`, `match_generic_method_deferred_arg_mismatch.av`, `places_for_struct_destructure.av`, `verbs_reduce_nil_init.av`, `visibility_type_part_clash/`) covering all 8 surviving refusal sites reported by `checker-mutants.py`.
* **Planted-defect campaign accuracy & atomic TSan stress (`tools/scheduled.sh`, `tools/plant-equivalent.tsv`, `tools/heap-matrix.py`):** added a checked-in `tools/plant-equivalent.tsv` with stale-equivalent detection, escalated non-equivalent tier-1 survivors to `matrix,gc-verify,gc-stress` in an isolated `$out/campaign-tier2` directory with a 7200 s aggregate deadline, replaced `NR==FNR` with `FILENAME == ...` across all `awk` passes in `tools/scheduled.sh` so empty files never swallow `results.tsv`, and strengthened `atomic_partners.av` and `atomic_starts.av` to concurrently stress `avant_gc_stats`, `avant_barrier`, and mature-space `bump_take` under ThreadSanitizer.

### Changed

* Rotated the pinned bootstrap seed across workflows and build scripts to `v0.86.0`.

## 0.86.0 - 2026-12-22

### Added

* **`else` guard ergonomics (`compiler/parser.av`, `compiler/checker.av`, `compiler/checker/guard.av`, `compiler/checker/spawn.av`, `compiler/mir/lower_union.av`):**
  * `else e { ... }` on 3-way `T? | E` unions now catches only the `Error` member(s) (`e: E`) and evaluates to `T?`, eliminating 3-arm `switch` boilerplate on optional-or-error APIs.
  * `return expr else e { ... }` is now supported directly on `return` statements.
  * Non-diverging fallback value expressions (`x = expr else e { fallback }`) are now supported alongside diverging guards (`return`, `break`, `continue`, `exit`), with full `Mutex.with` / `spawn` isolation checking and `check_switch_branch_bound` type checking.
* **`String`/`Bytes`/`Buf` convenience aliases (`compiler/checker/builtins.av`, `compiler/checker/verbs.av`, `compiler/mir/lower_str.av`):** added `find(p)` / `find(p, from)` (alias of `index_of`) on `String`, `Bytes`, and `Buf`, and `to_lower()` / `to_upper()` (aliases of `to_ascii_lower()` / `to_ascii_upper()`) on `String`.
* **Project-local `--mutate` default & `--mutate-all` (`compiler/test_cmd.av`, `compiler/mir/lower.av`, `compiler/mir/mutate.av`):** `avant test --mutate` without `--mutate-filter` now scopes mutation testing to project-local source files (respecting `[coverage] exclude` and skipping `tests/`, `deps/`, and `lib/std/`), with `--mutate-all` to opt into mutating stdlib and dependency files.
* **Default `.` path for `avant format --check` / `--write` (`compiler/main.av`):** running `avant format --check` or `avant format --write` with no path arguments now defaults to `.` (skipping hidden directories and `deps/`).

### Fixed

* **`gc.finalize` lambdas inside `spawn` (`compiler/checker/spawn.av`):** excluded `gc.finalize` finalizer lambdas from `verify_shared_lambda` so C-backed drivers capturing raw `Ptr(Void)?` handles in finalizers can be freely imported and used alongside `spawn` closures.
* **Absent `[coverage] exclude` directories (`compiler/test_cmd.av`):** non-existent directories listed in `[coverage] exclude` are now skipped gracefully instead of aborting `avant test --coverage`.
* **Diagnostic & documentation parity:** updated `README.md` (`String`, `Bytes`, `Buf`, `else` guards, `avant format`, `--mutate` / `--mutate-all`), fixed `verbs.av` start-argument error wording, and added regression tests (`tests/cases/test_string_aliases.av`, `tests/cases/test_else_guard.av`, `tests/cases/test_mutate_cli.av`, `tests/cases/test_format.av`, `tests/cases/test_driver_ffi_ergonomics.av`).

## 0.85.0 - 2026-12-21

### Added

* **Thread-safe opaque C handle table (`std.ffi.Handle`, `lib/std/ffi.av`, `runtime/avant_ffi.c`):** added `Handle` (`new`, `with_ptr`, `is_closed`, `close`, `begin_close`, `finish_close`) backed by an on-demand `avant_ffi.o` runtime object (linked only when `std.ffi` is imported) so `const class` C-driver wrappers can share native handles across `spawn` tasks with race-free teardown, single-winner close, and same-thread re-entrant close deadlock protection.
* **Built-in LCOV merge (`avant test --coverage-merge PATH` / `AVANT_COVERAGE_MERGE`):** added `--coverage-merge` (repeatable) to `avant test --coverage` (`compiler/cov_report.av`, `compiler/test_cmd.av`, `compiler/main.av`) to merge external LCOV files (such as specification or E2E suite runs) into the coverage report and `coverage/lcov.info` with `DA` / `BRDA` / `FNDA` unioning.
* **Moving fresh `if`-assigned values into `spawn` (`compiler/checker/guard.av`):** extended the isolation checker to recognize uniquely-owned fresh bindings from `if v = expr` (including verified `std.net` handle factories such as `listener.accept()` with unforgeable `owner_mod` checks) so concurrent servers can move accepted connections directly into `spawn { ... }`.

### Performance

* **Lock-free per-thread FFI call-pin stack (`runtime/avant_gc_roots.c`, `runtime/avant_gc_collect.c`, `runtime/avant_gc_los.c`, `runtime/avant_gc_heap.c`, `runtime/avant_gc_internal.h`):** replaced global `gc_heap.world` mutex acquisition on every multi-threaded `fun blocking` FFI `String`/`Bytes` pin with a per-thread lock-free `local_pins` stack materialized on demand at STW collection and exit verification boundaries. Lifted 8-thread shared NATS `publish` throughput by **2.64×** (`0.35× → 0.86×` of C `libnats`), NATS Pub/Sub by **+22.6%** (`0.76× → 1.09×` of C), and 8-thread MongoDB `Pool` throughput by **+11 points** (`0.85× → 0.96×` of C `libmongoc2`), while preserving LangArena 50-task wall time (`79.659 s` vs. `79.712 s` in v0.81.0, `24.13 MB` avg RSS).
* **On-demand `avant_ffi.o` linking (`compiler/pipeline.av`, `runtime/avant_ffi.c`, `runtime/build.sh`):** kept `std.ffi.Handle`'s `pthread_rwlock_*` symbols out of `avant_io.o` so non-FFI binaries preserve their `.plt`/`.text` alignment relative to `.avant_hot`.
* **Faster pre-PR gate (`tools/gate.sh`, `runtime/build.sh`):** cut `sh tools/gate.sh` wall time by **38.4%** (`9m10s → 5m39s`, `1.62×` faster) with zero correctness loss by defaulting to a single full suite pass on `C'` after proving `B → C' → D'` (`GATE_SUITE_B=1` opt-in), overlapping read-only lints (`gc-lint.sh`, `no-ledger-refs.sh`) with runtime/`B` builds, overlapping `format-check.sh` with `D'`, parallelizing `c-llvm`/`d-llvm` `__emit-ll`, and parallelizing remaining `runtime/build.sh` compile/merge steps.

### Changed

* Updated `README.md`, `CONTRIBUTING.md`, `tools/instruments.sh`, and regression tests (`tests/cases/test_driver_ffi_ergonomics.av`, `tests/tools/gate-shards.sh`, `tests/tools/gate-private-tmp.sh`, `tests/cases/test_tools.av`).

## 0.84.0 - 2026-12-21

### Added

* **Parallel mutation testing (`avant test --mutate --jobs N`):** parallelized mutant execution across `--jobs N` workers using `JobSched` with isolated per-worker `AVANT_MUTANT_ID` environments and native timeout enforcement, cutting multi-file mutation runs by 8–16×.
* **Untruncated coverage reporting (`--coverage-full-lines` / `AVANT_COVERAGE_FULL_LINES=1`):** added `--coverage-full-lines` to `avant test --coverage` so `Uncovered Line #s` prints every uncovered line without `...` truncation (documented in `README.md` and `avant test --help`).
* **Standing `mutate` instrument (`tools/instruments.sh`, `tools/wave-final.sh`):** added a pure in-process parallel `mutate` instrument covering the core pure-Avant stdlib codecs and parsers (`lib/std/{hex,path,msgpack,http_parse,json}.av`) with an enforced `--mutate-min 55` floor.

### Changed

* **Noise-free mutation targeting (`compiler/mir/mutate.av`, `compiler/mir/lower*.av`, `compiler/parser.av`, `compiler/expand.av`):** tagged user-written operations (`MStmt.user_op`) and compiler-synthesized expressions (`Expr.synthetic`) so `--mutate` skips compiler-generated internal operations (such as inlined `Array.push` capacity checks, `for`/range loop bounds, and internal switch scaffolding) while preserving all user arithmetic, comparisons, `String`/`Bytes` comparisons, compound assignments, and `switch` arms.
* **Stdlib test coverage & mutation hardening:** added deterministic regression suites (`tests/cases/test_std_hex_io_crypto_path_log.av`, `tests/cases/test_std_msgpack_coverage.av`, `tests/cases/test_std_lz4_fs_process_coverage.av`, `tests/cases/test_std_json_coverage.av`), lifting `lib/std/{hex,io,crypto,path,fs}.av` to `100%`, `lib/std/log.av` to `99%`, `lib/std/msgpack.av` to `97%`, `lib/std/json.av` to `96%`, `lib/std/process.av` to `92%`, and `lib/std/lz4.av` to `84%` (`100%` funcs).
* Rotated the bootstrap seed to `v0.83.0`.

### Fixed

* **Coverage reporting accuracy (`compiler/mir/lower.av`, `compiler/test_cmd.av`):** skipped coverage instrumentation on compiler-synthesized `__avant_*` helpers (such as `__avant_error_text` and `__avant_heal`), suppressed the misleading all-`0%` coverage table when no test files compile, and reported `pub import`-only facade files (including multi-line `pub import { ... }` blocks) as `-` instead of `0%`.
* **Cross-file mutation unioning & deduplication (`compiler/test_cmd.av`):** fixed `--mutate` to union killed mutants across every test file in a multi-file run rather than overwriting with the last file's results, and disambiguated per-file mutant occurrence keys.
* **Test suite coverage litter (`tests/cases/test_runtime_cloexec_hardening.av`, `tests/cases/test_types_rec_union_defer.av`):** isolated coverage sub-invocations so running the test suite leaves zero `./coverage/lcov.info` files in the repository root.

## 0.83.0 - 2026-12-20

### Added

* **`std.fs.mtime_ns(path)` (`lib/std/fs.av`, `runtime/avant_sys.c`):** returns a file or directory's modification time in nanoseconds since the Unix epoch (`Int | IoError`), supporting pre-1970 negative timestamps, rejecting NUL bytes (`EINVAL`), and guarding `int64_t` nanosecond range via `__int128` (`EOVERFLOW`).
* **Fast HTTP-oriented gzip (`lib/std/zlib.av`):** added `Bytes.gzip_compress_fast` backed by a single-pass fixed-Huffman level-1 DEFLATE encoder (`z_deflate_fast`) with exact fixed-Huffman `9/8×` output-size bounds checking.
* **`std.json.JsonBuilder.new(cap: 0, dst: nil)` (`lib/std/json.av`):** added optional initial capacity and target `Buf` parameters to `JsonBuilder.new` alongside `JsonBuilder.into(buf)`.

### Performance

* **HTTP server & query/header fast paths (`runtime/http/http_wire.c`, `runtime/http/http_server_core.c`, `lib/std/http.av`):** added a single-pass plain-ASCII fast path in `pct_decode`, stack buffers (`32` entries / `512` bytes) in `avant_http_params_pack`, direct single-parameter lookup (`avant_http_param_get`) backing `Request.param(name)`, direct single-header lookup (`avant_http_req_header_now`) backing `Request.header(name)` without packing all request headers, and a `200 OK` status-line fast path in `write_response`.
* **Multi-threaded GC scaling (`runtime/avant_gc_collect.c`, `runtime/avant_gc_los.c`, `runtime/avant_gc_internal.h`):** graduated multi-threaded servers out of the nursery start phase after `32` young collections (`nt > 1`), scaled the multi-threaded large-object spare cache up to `min(nt * 8, 64)` (`4 MiB` budget) while preserving the single-threaded `2` / `1 MiB` floor, and added a lock-free same-page-count fast path in `avant_gc_large_trim`.
* **`std.json.JsonBuilder` & integer formatting (`lib/std/json.av`, `runtime/avant_buf.c`, `runtime/avant_str.c`):** replaced `JsonBuilder`'s heap stacks with 64-bit `kinds`/`non_empty` bitmasks (with lazy overflow arrays past depth 64), switched single-byte punctuation to `push_byte`, fused `set(name, v)`, fast-pathed short strings (`< 32` bytes) in `builder_escape`, added direct-write formatting in `avant_buf_push_fmt_i`, and added a `< 10000` direct 2-digit table fast path in `avant_fmt_int_text`.
* **8-core HTTP/1.1 benchmark results (`taskset -c 0-7` server vs. `taskset -c 8-15` `wrk -t8 -c512`, `0` errors):** `baseline11 GET` `407–413k req/s`, `baseline11 POST` `414,534 req/s`, `baseline11 PIPE16` `4,373,293 req/s` (+26.7% vs. baseline), `json-50 raw` `218,203 req/s` (+23.1%), `json-50 gzip` `75,013 req/s` (+158%), `static` `160,645 req/s` (+164%), `echo 10KiB` `249,840 req/s` (+6.5%), at `9.7 MiB` peak RSS (`VmHWM`).

### Changed

* Updated `README.md` with documentation for `fs.mtime_ns`, `Bytes.gzip_compress_fast`, and `JsonBuilder.new(cap:, dst:)`, and expanded regression tests (`tests/cases/test_fs_mtime_and_http_params.av`, `tests/cases/test_std_zlib.av`, `tests/cases/test_std_json.av`).

## 0.82.0 - 2026-12-19

### Added

* **`std.time.Duration` (`lib/std/time.av`):** added a single-word signed 64-bit nanosecond `Duration` value struct (±292-year range, zero heap allocation, structural equality) with constructors on both `Duration.*` and `time.*` (`nanos`, `micros`, `millis`, `seconds`, `minutes`, `hours`, `days`), `Time.add`/`sub`/`diff`, `time.sleep(Duration)`, `Int.MIN`-safe arithmetic, and lossless `Duration.to_s()` formatting (`tests/cases/test_std_time.av`, 83 checks).
* **Read-only public fields (`pub get`):** added `pub get field: Type` on classes and structs so fields are readable from any module while writes (direct assignment, compound assignment, nested value-struct field mutation), external struct literals, and `json.decode` are restricted to the declaring module; contextual `pub get: Type` fields remain valid (`tests/cases/test_pub_get.av`, 17 checks).
* **`pub import` re-exports & package-prefixed dependency imports:** added selective (`pub import mod { A, B }`) and whole-module (`pub import mod`) transitive re-exports (including qualified `facade.Type`, `facade.fn`, and `facade.const`), plus automatic `<pkg>.` logical module prefixing for fetched dependencies so packages can expose single-import facades without colliding across dependency or application modules (`tests/cases/test_pub_import_and_pkg_prefix.av`, 12 checks).
* **Trailing lambdas after arguments (`f(args) (params) { ... }`):** extended call syntax to accept a trailing `(params) { ... }` lambda directly after `)` alongside positional or named arguments, with automatic relocation to a defaulted final `fn` parameter across instance methods, static type methods, free functions, and qualified functions, formatted canonically by `avant format` (`tests/cases/test_trailing_lambda.av`, 10 checks).

### Changed

* Updated `README.md` with documentation and verified examples for `std.time.Duration`, `pub get`, `pub import`, package-prefixed dependency imports, and trailing lambdas after arguments.

## 0.81.0 - 2026-12-18

### Added

* Parallel `std.zlib` compression (`lib/std/zlib.av`): added `Bytes.compress_parallel` and `Bytes.gzip_compress_parallel`, splitting inputs `>= 512 KiB` into independent 256 KiB DEFLATE chunks joined at byte-aligned `SYNC_FLUSH` boundaries (`BFINAL=1` on the final chunk) with parallel Adler-32 / CRC-32 combined via `z_adler32_combine` / `z_crc32_combine` (deterministic single-member RFC 1950/1951/1952 output, sequential fallback below 512 KiB).
* Zero-copy CRC-32 range API (`lib/std/digest.av`): added `digest.crc32_range(data, start, stop)` and `digest.crc32_update_range(crc, data, start, stop)` backed by the existing PCLMULQDQ/AVX, PCLMULQDQ/SSE4.2, and scalar kernels with `Bytes.slice`-matching bounds traps (`crc32_update` delegates to `crc32_update_range`).
* JSON response helper (`lib/std/http.av`): added `http.Response.json(body, status = 200)` with `Content-Type: application/json`, skipping per-request header validation and extra struct copying.
* Two new 5-language benchmark suites: **Core Internals** (`bench/internals/`, 28 focused cases across `Hash`, `String`, `Array`, and `Buf`) and **Real World** (`bench/real-world/`, outcome-first workloads comparing Avant's pure-Avant stdlib against each reference language's fastest idiomatic production libraries, plus HTTP JSON routing API and operational footprint).

### Performance

* **SwissTable `Hash` (`runtime/avant_hash.c`):** implemented 16-byte aligned baseline-SSE2 control groups for the open layout (`0x80 | h2` live tags, `0x00` empty, `0x02` non-reusable tombstones preserving duplicate-free `order[]` iteration, `0x03` pending compaction), triangular group stepping at `7/8` load factor for `cap >= 16` (`3/4` for `cap == 8` and compact), unified `fmax / 4` compaction headroom, and `_Static_assert`s on all `AvantHash` offsets. `Map::IntChurn` improved `0.505 → 0.413 s` (−18.2%, fastest of all 6 languages in the second half).
* **`Array` and `String` runtime (`runtime/avant_array.c`, `runtime/avant_str.c`):** added baseline-SSE2 `reverse_u64` and typed `1/2/4/8/16`-byte specializations in `avant_array_reverse`, single-pass sorted/reverse fast paths in `avant_array_sort_i64`, exact-capacity `avant_array_reserve` and `1.5×` growth above `256 KiB`, baseline-SSE2 `find_sub` and `avant_str_ascii_case`, a 256-slot stack offset cache in `split_limit` and `avant_str_replace`, inline bump allocation fast paths, and `copy_short` in `avant_str_join`.
* **LLVM / MIR inlining and promotion (`compiler/llvm/emit.av`, `compiler/llvm/emit_gc.av`, `compiler/mir/runtime.av`):** inlined `ll_buf_push_str`, `ll_str_affix` (`starts_with`/`ends_with`), and `ll_hash_walk{,_key,_val}` (with a dense `size == used` fast path); marked `memcmp`, `avant_hash_walk{,_key,_val,_ok}`, and `avant_hash_size` read-only; and added single-local `Buf` promotion in `ll_buf_promo_plan` (`buf_push_byte` `37 → 8 ms`).
* **GC RSS footprint & scaling (`runtime/avant_gc_{internal.h,collect.c,los.c}`):** lowered `YOUNG_BYTES_START` to `256 KiB`, tightened `LOS_SPARE_MAX = 2` / `LOS_SPARE_BUDGET = 1 MiB`, switched `gc_young_start_large` to gradual `min(bytes * 1.25, dflt)` growth, scaled the start-phase nursery floor with registered mutator threads (`min(nt * 2 * BLOCK_SIZE, dflt)`, fixing 32-thread HTTP JSON API throughput from `40,297 → 185,218 req/s` while keeping 1–4 thread programs at `256 KiB`), and added `gc_heap.young_large_new` so live young-large survivors cannot re-trigger young collections on every subsequent small-LOS allocation (eliminating a `+3.98 s` `Matmul::Single` thrash and cutting `gzip_par_comp` `64 → 31 ms`).
* **Full release benchmarks (2026-12-18, `--release --cpu=v3`, see `BENCHMARKS.md`):**
  * **LangArena (50 tasks):** **79.712 s** total wall (down from `80.829 s` in v0.79.0; total compile time `16.381 s` across all 50 tasks), **24.09 MB** average peak RSS (down from `24.4 MB`), **35/50 wins**, median `1.00×` vs. best of 5 (max `1.29×`), median `0.88×` vs. best non-Avant. Worst delta vs. v0.79.0 is `+0.091 s` on `Calculator::Interpreter` (still a win, `−2.7 MB` RSS).
  * **Second half (52 held-out tasks):** **83.511 s** total wall (`+0.160 s` vs. v0.79.0; **43.4 MB** avg peak RSS, down from `44.4 MB`; **13/52 wins**; combined 102-task total **163.223 s** vs. `164.180 s` in v0.79.0). Only material regression: `Conc::SharedMap` `1.772 → 2.211 s` (`+0.439 s`, still `1.70×` faster than C `3.748 s` and `1.15×` faster than Rust `2.544 s`, while dropping peak RSS `33.6 → 27.4 MB`, `−18.5%`, from the tighter nursery/SwissTable footprint).
  * **HTTP / WebSocket:** Method A8 **352,960 req/s** (`3.8 MB`), Method B (16-pipelined, 900 conns) **4,174,777 req/s** (`4.2 MB`, `0` alloc/req), WebSocket echo **79,792 msg/s** (`4.5 MB`, down from `5.4 MB`). Autobahn|Testsuite v25.10.1: **517/517 passed** (`OK=512`, `NON-STRICT=2`, `INFORMATIONAL=3`, `FAILED=0`).
  * **Valk GC:** whole process **0.522 s** (down from `0.548 s`, faster than Valk `0.535 s`), `85.7 MB` peak RSS.
  * **SQLite / TLS:** `std.sqlite` **349 ms** (`11.7 MB`), `std.tls` **1,111 ms** (`192 ms` bulk, fastest of 5).
  * **Real World:** `parallel_crc` `3 ms` (`218 → 3 ms` via `digest.crc32_range`), `gzip_par_comp` `31 ms`, `json_api` `185,218 req/s` (`6.5 MB`, beating Go `fasthttp` `164,102 req/s` at `24.9 MB`), cold RSS `2.4 MB`.

### Fixed

* Reset all five per-function LLVM promotion fields (`buf_promo`, `str_promo`, `str_promo_ptr`, `arr_sz_promo`, `arr_promo`) at the top of `ll_function` to prevent cross-function stale shadow-slot state.
* Removed the unreachable `nd <= 8` branch in `lib/std/float_fmt.av`.
* Replaced hardcoded `line[31..]` offset slicing in `dfa_line_owners` (`compiler/pipeline.av`) with `hdr.size`.

### Changed

* Renamed internal regex scanner identifiers and files from `re2c_*` to `dfa_*` (`compiler/re2c_pat.av` → `compiler/regex_pat.av`, `avant_re2c_*` → `avant_dfa_*`, `regex_from_re2c` → `regex_from_dfa`, `/*!re2c` → `/*!dfa`, and the stderr fallback prefix `re2c:` → `dfa:`).
* Updated `BENCHMARKS.md` and `README.md` to remove stale references to retired vendored C libraries (`yyjson`, `aklomp/base64`, `crc32-chromium`, `xxHash`, `BLAKE3`, and `re2c`).
* The compiler is built from v0.80.0.

## 0.80.0 - 2026-12-18

### Added

* Pure-Avant `std.lz4` (`lib/std/lz4.av`): replaced vendored `lz4` v1.11.1 (`runtime/third_party/lz4/`) and `runtime/avant_lz4.c` with a pure-Avant implementation covering fast block, HC levels 1–12 (hash chain + lazy matching), and full LZ4 frame format v1.6.4 (independent/linked blocks, block/content checksums, content size, skippable frames, dictionary-ID rejection, and `UInt32` XXH32), verified byte-for-byte across 288 interop cases against C `lz4` v1.11.1 (`−12,095` net lines; `tests/cases/test_std_lz4.av`, 48 checks).
* Pure-Avant `std.float_fmt` (`lib/std/float_fmt.av`): added a pure-Avant Zmij shortest-roundtrip `Float64` formatter with a 649-entry 128-bit power-of-10 cache via `std.bits.mul`, zero-allocation register digit extraction, a branchless 8-digit fast path, and direct `(-6, 21]` fixed-band/exponent formatting (verified 0 diffs across all edge cases, 4,092 powers of 2, subnormals, and 1,000,000 random IEEE-754 doubles; 60.6 ns/float vs. 49.6 ns/float SSE4.1 C `zmij`; `runtime/third_party/zmij/` stays temporarily for remaining C runtime callers).
* Built-in HTTP/1.x parser (`runtime/http/http_parse.c`): replaced vendored `picohttpparser` (`runtime/third_party/picohttpparser/`) with a self-contained `static inline` request, response, and chunked transfer-coding parser folded directly into `runtime/avant_http.c`, using a 256-byte RFC 9110 `tchar` lookup table and baseline SSE2 (`<emmintrin.h>`) 16-byte scanning with a portable scalar fallback (`0` non-SSE2 instructions; `1.41×–2.20×` faster than baseline-SSE2 `picohttpparser` on micro-benchmarks while keeping `avant_http.o` `.text` 483 bytes smaller at 126,404 B before subsequent WebSocket additions).
* Scoped zero-copy WebSocket views (`std.http`, `runtime/http/ws_server.c`): added `WsView`, `Server.websocket_view`, `Server.websocket_view_fallback`, and `WsConn.send_view` so handlers can inspect, echo, or forward incoming WebSocket payloads directly from the receive buffer with zero GC allocation and zero payload copy (leaving `Server.websocket` and owned `WsMessage` unchanged). `WsView` carries a private `Ptr(Void)` (preventing escape across `spawn`) and a per-dispatch `uint64_t` generation token; expired reads return `nil`/empty and expired `send_view` calls return `WsSendError.closed` (`tests/cases/test_ws_view.av`, 17 checks).
* RFC 7692 WebSocket `permessage-deflate` & raw DEFLATE / `SYNC_FLUSH` (`lib/std/zlib.av`, `lib/std/http.av`, `runtime/http/ws_server.c`): added `deflate_raw`, `deflate_raw_sync`, `inflate_raw`, and `inflate_raw_sync` (`window_bits` 8–15, optional preset sliding-window dictionary, and `max_size` decompression cap) to pure-Avant `std.zlib`, and wired strict RFC 7692 `permessage-deflate` negotiation (`server_no_context_takeover`, `client_no_context_takeover`, `server_max_window_bits`, `client_max_window_bits`, `RSV1` validation, per-connection owner-thread inflate dictionary, quote-aware extension header parsing, and proportional compressed-frame slack restricted to `RSV1` frames) into `std.http` with zero overhead on uncompressed connections (`tests/cases/test_ws_deflate.av`, 31 checks).
* Full Autobahn|Testsuite conformance (`tools/autobahn.sh`): passes **517/517** cases on Autobahn|Testsuite v25.10.1 (`OK=512`, `NON-STRICT=2`, `INFORMATIONAL=3`, `FAILED=0`, including `216/216 OK` across all `permessage-deflate` sections `12.1.*–13.7.*`). `AUTOBAHN_ALL=1` runs sections `12.*` and `13.*` in per-group batches so PyPy report memory stays bounded.

### Performance

* `std.json` parsing & lookup (`lib/std/json.av`): added SWAR 8-digit fractional-digit chunk parsing, `mant.wrap_i().to_f()`, pure `switch`-based `j_pow10_fast`, and split `j_get` / `j_get_slow` with inline 1-byte key comparison in `j_ord_get`. On `--release --cpu=v3`, `Json::ParseDom` improved `0.375 s → 0.26 s` (−30.7%, faster than v0.77.0 `yyjson` `0.270 s`) and `Json::ParseMapping` improved `0.855 s → 0.64 s` (−25.1%, faster than v0.77.0 `yyjson` `0.691 s`; `−206M` instructions, `−58.5%` branch misses).
* LLVM codegen (`compiler/llvm/emit.av`, `compiler/llvm/emit_gc.av`): simplified the `ll_simd_load` (`str_promo_ptr`) bounds check for SCEV elimination (`Base64::Encode` `−187.6M` instructions / `−6.3%`, `−62.5M` branches / `−19.0%`; `Base64::Decode` `−100.0M` instructions / `−3.5%`), and added an inline `ll_buf_ensure` fast path for `avant_buf_ensure` / `avant_bytes_ensure`.
* WebSocket zero-copy `WsView` scaling (`denoland/fastwebsockets` `load_test`, `ulimit -n 65536`, `bench/http/avant_ws.av`): peak RSS dropped by `1.05–1.35 MB` (`−20%` to `−30%`) across all 25 measured cells (`1 / 4 / 8 / 16 / 32` threads × 5 profiles); at `threads=1`, throughput rose `+7.5%` to `+13.2%` on every profile (`100×20B` `81,970 → 88,126 msg/s` at `2.89 MB`, `10×16384B` `48,069 → 53,392 msg/s` at `2.85 MB`, `200×16384B` `46,392 → 52,507 msg/s` at `2.96 MB`, `500×16384B` `46,274 → 52,037 msg/s` at `3.20 MB`), peaking at `54,952 msg/s` (`+17.5%`, `3.02 MB`) on `10×16384B` at `threads=4`.
* `std.zlib` raw DEFLATE `SYNC_FLUSH` (`--release --cpu=v3`, 16,240 B JSON-like payload → 243 B): `deflate_raw_sync` at `721 MB/s`, `inflate_raw_sync` at `1,546 MB/s`.

### Fixed

* Tracked runtime freezes (`g_task_frozen` via `avant_value_freeze` vs. `avant_value_freeze_const` in `runtime/avant_rt_traps.c`, `runtime/avant_hash.c`, `runtime/avant_gc_roots.c`, and `runtime/avant_rt.exports`) so single-threaded HTTP servers (`loops = 1`) that also import modules with `const` lookup arrays report `"a constant holds or a running task reads"` instead of `"a constant holds"` when mutating a handler-captured `Array` or `Hash`.
* Applied defensive hardening across `http_parse.c` (`last_len > len`, `INT_MAX` offset truncation, `NULL` buffer guard, zero-length `memmove` skip), `ws_server.c` (`RSV1`-only proportional `max_message` slack, OOM → `1011` on `inflate_dict` updates, quote-aware `,`/`;` scanning and trailing-semicolon rejection in `Sec-WebSocket-Extensions`, `snprintf` upper-bound checks, control-frame `RSV1` stripping), and `std.lz4`.

### Changed

* Removed retired empty runtime stubs (`runtime/avant_codec.c`, `runtime/avant_wide.c`) and the legacy `avant_digest_sha256_hex` bootstrap shim (`runtime/avant_digest.c`).
* Removed 2 more vendored C trees (`lz4` and `picohttpparser`); only 3 vendored trees remain in `runtime/third_party/` (`pcre2`, `sqlite`, `zmij`).
* Published `README.md` / `BENCHMARKS.md` cross-language benchmark tables are retained from v0.79.0; a full cross-language re-benchmark is scheduled after the upcoming core-runtime migration release.
* Verification summary: 284 Avant test suites, 31,697 tests, verified with byte-identical bootstrap fixed point (`C' = D'`), `tools/no-ledger-refs.sh`, `tools/format-check.sh`, `tools/http-seam.sh check` + `diff 100000`, `tests/tools/ci-local.sh` (17/17), `tools/package.sh` + `smoke.sh` + `isa-check.sh`, ASan/UBSan/TSan (0 reports at 0 sites), and Autobahn|Testsuite v25.10.1 (517/517, 0 failures).
* The compiler is built from v0.79.0.

## 0.79.0 - 2026-12-17

### Added

* Pure-Avant `std.digest` (CRC-32, SHA-256, XXH3, BLAKE3): replaced vendored `crc32-chromium`, `sha-intrinsics`, `xxHash`, and `BLAKE3` with pure-Avant SIMD implementations (`PCLMULQDQ` CRC-32, `SHA-NI` SHA-256, and AVX2/SSE2 XXH3 and BLAKE3 with portable fallbacks), keeping `runtime/avant_digest.c` only for HMAC-SHA256, PBKDF2, CPUID reporting, and the temporary bootstrap `avant_digest_sha256_hex` shim.
* Pure-Avant `std.base64` (`lib/std/base64.av`): replaced vendored `aklomp/base64` with an AVX2/SSSE3 pure-Avant codec using split-128 overlapping stores (`low16`/`high16` via `buf_store_u8x16`) and `pavgb` + `pshufb` + `paddsb` two-step ASCII classification with full strict validation.
* Pure-Avant `std.zlib` (`lib/std/zlib.av`, `lib/std/simd.av`, `compiler/llvm/`): replaced vendored `zlib` 1.3.2 and `runtime/avant_zlib.c` with a pure-Avant RFC 1950/1951/1952 DEFLATE/zlib/gzip implementation featuring AVX2/SSSE3 Adler-32 (`sad_u8` / `add_u16`), packed 32-bit `9-bit`/`7-bit` Huffman tables, pure-leaf `z_inflate_block` with SIMD wildcard match copies, `Int32` hash/chain/token tables, dynamic/fixed/stored DEFLATE, and adaptive incompressible skip; added inline `buf_load_u8x16`/`buf_load_u8x32`, `sad_u8`, and `add_u16` to `std.simd`.
* Pure-Avant `std.json` (`lib/std/json.av`, `compiler/checker/json_codec.av`): replaced vendored `yyjson` v0.10.0 and `runtime/avant_json.c` with a pure-Avant flat-tape DOM parser and serializer using negative packed error returns, a 2-mask AVX2 string scan, an intrusive parent-link stack inside the tape, clamped initial `tape.reserve` (`<= 16,777,216`), and direct local `JsonOrd` cursors in the compiler codec.
* In-compiler regex DFA/PikeVM scanner generator (`compiler/regex_dfa.av`, `compiler/pipeline.av`): replaced the external `re2c` binary with an in-process Thompson NFA → subset-construction DFA (capped at 512 states with byte equivalence classes, bounded AST expansion/nesting depth, quote/class-aware block scanning, baseline SSE2 2-byte start-state prefilter, negated self-loop scans, fixed-offset group-1 captures, and a bounded non-recursive leftmost-first PikeVM for variable-offset group-1 captures); removed `tools/build-re2c.sh`, `tests/tools/build-re2c.sh`, `.github/runner-speed.sh`, and all external `re2c` build/cache/packaging steps across `tools/` and `.github/workflows/*.yml`, renaming internal scratch files to `regex_scan.in`/`regex_scan.c`.
* Built-in Linux `epoll` HTTP/WebSocket transport (`runtime/http/http_transport.c`): replaced vendored `uSockets` (28 files, 6 `us_*.o` link objects) with a lean C11 `epoll` transport folded directly into `avant_http.o`, natively preserving all eight former local patches (`MSG_NOSIGNAL`, `last_write_failed`, `accept` `EMFILE`/`ENFILE`/`ENOBUFS`/`ENOMEM` pause/resume hook, `EINTR` retry and `errno`/`SO_ERROR` close codes, fatal-write `shutdown(SHUT_WR)`, `SO_REUSEPORT`+`SO_REUSEADDR` on port 0, complete OOM/fd cleanup, and readable-gated full-buffer re-reads), while adding `CLOCK_MONOTONIC` timerfd, atomic-coalesced `eventfd` wakeups (`__ATOMIC_SEQ_CST`), `O(1)` ready-poll invalidation, proper `fallthrough` poll counting, `avant_socket_writev` (`sendmsg` + `MSG_NOSIGNAL`), and a 64 KiB per-loop receive buffer.
* Autobahn|Testsuite WebSocket conformance harness (`tools/autobahn.sh`, `tests/autobahn/server.av`, `tests/autobahn/fuzzingclient.json`): added a reusable conformance runner supporting `wstest` or `docker` (`crossbario/autobahn-testsuite`, with `AUTOBAHN_DOCKER` and `AUTOBAHN_ALL=1` overrides); verified 301/301 core RFC 6455 cases with `OK=296`, `NON-STRICT=2` (`6.4.3`/`6.4.4`), `INFORMATIONAL=3` (`7.1.6`/`7.13.1`/`7.13.2`), `FAILED=0` (excluding `12.*`/`13.*` `permessage-deflate`, not yet implemented).

### Performance

* Compiler-wide LLVM `Array` field promotion & `str_promo_ptr` (`compiler/llvm/emit_core.av`, `compiler/llvm/emit_gc.av`, `compiler/llvm/emit.av`): promoted scalar-element `Array` header fields (`data`/`size`/`cap`) into registers with flush/reload around `arrgrow`, `avant_gc_poll`, and non-pure calls (`ll_arr_promo`); marked large `@target_feature` kernels (`>= 64` MIR blocks) `noinline` to prevent dispatch-wrapper frame merging under `--cpu=v3`; and added `str_promo_ptr` in `mfk_leaf` functions.
* Literal regex prefilter (`runtime/avant_re.c`): added a baseline SSE2 16-byte 2-byte-fingerprint prefilter to `re_lit_count` (`Etc::LogParser` 0.960 s → 0.748 s, −22.1%, fastest of all 5 languages; `Template::Regex` 1.420 s → 1.335 s, −6.0%).
* WebSocket fast path & memory efficiency (`runtime/http/ws_server.c`, `runtime/http/http_server.c`, `runtime/http/http_server_core.c`, `runtime/http/http_wire.c`, `runtime/http/ws_client.c`, `lib/std/http.av`): added a zero-copy WebSocket receive fast path borrowing the loop's shared `recv_buf` when `conn->len == 0` (plus 8 KiB idle buffer shrink), lazy-allocated per-thread 16 KiB corking on multi-frame `recv` bursts (freed on loop exit), 16-iovec `avant_socket_writev` batching in `ws_flush`, a lock-free owner-thread `ws_send_frame_as` fast path (with atomic `shared` transition and `ws_prepend_locked` for short-write remainders), baseline SSE2 ASCII-fast-path and incremental 5-byte-carry UTF-8 validation (failing fast with `1007` before `FIN`), baseline SSE2 unaligned 64B/16B unmasking, fused client copy-mask, a buffered fork-safe 1024-byte `getrandom(2)` CSPRNG, `avant_alloc_unzeroed` in `make_bytes`/`make_string`, packed `avant_ws_event_meta` dispatch, and a `g_ws_active_conn` fast path in `ws_send_direct`. At 500×16 KiB WebSocket echo (`denoland/fastwebsockets` `load_test`), peak RSS dropped from 15.7 MB to 6.2 MB (`t32`) / 4.3 MB (`t1`).

### Fixed

* Scaled the WebSocket continuation-frame cap to `min(1_048_576, 1024 + assembled_bytes / 64)` (`ws_server.c`, `ws_client.c`) so 0-byte and tiny-fragment floods are still rejected with `1009` at 1,025 frames while legitimate finely fragmented large messages (such as Autobahn `9.3.1–9.4.4`, 4 MiB in 64-byte fragments plus trailing `FIN` frame) succeed.
* Fixed audit findings across the new pure-Avant modules and WebSocket fast path, including `re_lit_compile` `first_bytes` overflow on `>= 10` distinct first bytes, exponential DAG expansion on nested `{64}` regex repeats, `ws_uncork` chunk-boundary flushing when `t_ws_cork_len > ws_write_chunk`, `ws_fail` flushing corked bytes before setting `dead` so close `1011` is sent on handler traps, and `ws_send_frame_as` checking `close_queued` under `qmu` on `EAGAIN`.

### Changed

* Removed 8 vendored C trees (`crc32-chromium`, `sha-intrinsics`, `aklomp/base64`, `xxHash`, `BLAKE3`, `zlib`, `yyjson`, `uSockets`) plus the external `re2c` binary; only 5 vendored trees remain in `runtime/third_party/` (`lz4`, `pcre2`, `picohttpparser`, `sqlite`, `zmij`).
* Full release benchmark results (`BENCHMARKS.md`, `README.md`, measured on 2026-12-17 with `--release --cpu=v3`, median of 3 rounds, vs. v0.77.0 since v0.78.0 retained v0.77.0 tables): LangArena 50 tasks in 80.829 s (35/50 wins; 24.4 MB average peak RSS; 15.732 s total compile time; 1.70×–3.85× faster than C, Rust, Crystal, and Go; `Etc::LogParser` −22.1%, `Base64::Decode` −15.8%, `Json::Generate` −9.1%, `Template::Regex` −6.0%); 52-task held-out second half in 83.351 s (down from 84.235 s, −1.05%; 44.4 MB average peak RSS; 14/52 wins, up from 13/52; 164.180 s combined across all 102 tasks, 1.38×–2.64× faster than the five references; 15.93 s compile time); HTTP/WebSocket at 350,838 req/s (A8, up from 348,867), 4,132,818 req/s (16-pipelined, `ulimit -n 65536`, 4.2 MB RSS), and 77,093 msg/s WS; Valk GC 0.528 s (`--release`, 85.7 MB RSS, improved from 0.531 s); `std.sqlite` 349 ms; `std.tls` 1,118 ms (improved from 1,127 ms).
* Notable release-over-release regressions / tradeoffs vs. v0.77.0: `Matmul::T8` (0.552 s → 0.732 s, still #1 vs. all references; bimodal 8-thread NUMA scheduling across rounds: 0.756 s / 0.568 s / 0.732 s); `Json::ParseMapping` (0.691 s → 0.855 s, 1.15× C Clang) and `Json::ParseDom` (0.270 s → 0.375 s, 1.28× C Clang) from replacing vendored `yyjson` with fresh pure-Avant `std.json` allocations on repeated small-to-medium coordinate docs (an optional reusable `JsonParser` is queued; note `Json::Generate` improved −9.1% and `Json::Requests` improved 1.306 s → 1.252 s); `Base64::Encode` (0.451 s → 0.531 s, 1.07× C Clang) from replacing vendored `aklomp/base64` (offset by `Base64::Decode` −15.8%).
* Verification summary: 281 Avant test suites, 31,639 tests (including new regression suites for `std.digest`, `std.base64`, `std.zlib`, `std.json`, `ll_arr_promo`, regex DFA/PikeVM, and WebSocket corking/UTF-8/fragmentation), verified with byte-identical bootstrap fixed point (`C' = D'`), `tools/bench-report.py --check`, `tools/no-ledger-refs.sh`, `tools/format-check.sh`, `tools/package.sh` + `isa-check` (baseline x86-64, glibc 2.38), `tests/tools/ci-local.sh` (17/17), ASan/UBSan/TSan (0 reports at 0 sites), and Autobahn|Testsuite v25.10.1 (301/301 core RFC 6455 cases, 0 failures).
* The compiler is built from v0.78.0.

## 0.78.0 - 2026-12-17

### Added

* Portable SIMD & runtime CPUID (`lib/std/simd.av`, `runtime/avant_io.c`, `runtime/avant_rt.h`, `compiler/llvm/emit.av`): added zero-allocation value structs `U8x16` and `U8x32` lowered directly to LLVM vector IR (`zero`, `splat`, `from_words`, inline bounds-checked `load` over flat `Bytes` and sliced views, bitwise ops, `lane`, `low16`/`high16`, unsigned `eq`/`lt`/`le`/`gt`/`ge` returning `UInt64` bitmasks, and portable `U8x16.add_u32` / `bswap_u32`); added cached runtime CPUID feature detection `avant_cpu_features()` (`std.simd.cpu_features()` and `cpu_has_*()` for `ssse3`, `sse41`, `sse42`, `pclmul`, `avx`, `avx2`, `bmi1`, `bmi2`, `sha`, `aes`, gating AVX/AVX2 on OSXSAVE + XGETBV(0) + AVX and honoring `AVANT_CPU_PORTABLE=1`); and added hardware-accelerated `U8x16.swizzle`, `U8x32.swizzle`, `clmul_{00,01,10,11}`, `sha256_rnds2`, `sha256_msg1`, and `sha256_msg2` intrinsics.
* `@target_feature("...")` function attribute (`compiler/token.av`, `compiler/lexer.av`, `compiler/format.av`, `compiler/ast.av`, `compiler/parser.av`, `compiler/mir/`, `compiler/llvm/`, `runtime/avant_llvm.c`): added per-function `@target_feature("...")` annotations validated against a strict allowlist (`ssse3`, `sse4.1`, `sse4.2`, `pclmul`, `avx`, `avx2`, `bmi1`, `bmi2`, `sha`, `aes`; disallowed on `main` and non-functions), emitting deduplicated LLVM `target-features` attribute groups without raising the binary's ELF ISA requirement (and preserving host `LLVMGetHostCPUFeatures()` under `--cpu=native`).
* Pure-Avant `std.http_parse` (`lib/std/http_parse.av`): added a streaming-first, zero-allocation, zero-copy HTTP/1.x request and response parser (`parse_request`, `parse_response`, `parse_headers_at`) built on `std.simd` with RFC 9110 `tchar` validation, RFC 9112 `VCHAR` path checking, HTAB support, OWS trimming, rejection of `obs-fold`/bare CR/NUL/non-ASCII paths, and explicit `max_headers` caps (`1.07×–2.03×` C `picohttpparser` on baseline SSE2 and `0.99×–1.35×` on `x86-64-v3`).
* `Buf` bulk operations (`runtime/avant_buf.c`, `runtime/avant_rt.h`, `compiler/checker/builtins.av`, `compiler/llvm/emit_gc.av`): added `Buf.append_within(src, len)` (with overflow-guarded doubling `memcpy` for overlapping distances `>= 16`), `Buf.write_u32_le(off, val)`, and `Bytes` support for `Buf.push_slice`, backed by strictly guarded inline LLVM 16-byte wild-copy fast paths.
* Standard library parity benchmark harness (`bench/stdlib-parity/`): added deterministic parity benchmarks and conformance checks comparing pure-Avant `http_parse`, `lz4_codec` (raw block + frame + XXH32 shadow candidate), and `digest_hash` (pure-Avant `PCLMULQDQ` CRC-32 and `SHA-NI` SHA-256 shadow candidates reaching `0.93×–0.998×` and `0.98×–1.000×` vendored C on 4 KB–1 MB inputs, ready to graduate into `std.digest` once `v0.78.0` rotates the bootstrap seed).

### Performance

* LLVM parameter promotion & bounds-check collapse (`compiler/llvm/emit_core.av`, `compiler/llvm/emit_gc.av`, `compiler/llvm/emit.av`): hoisted read-only `String`/`Bytes` `is_view`, `len`, and `flat_len` metadata into entry-block SSA (`ll_str_promo`), collapsed promoted `Bytes.read_*` and `u8x{16,32}_load` checks into a single unsigned `icmp ult`, skipped redundant null/view checks in `ll_buf_push_slice` and `ll_buf_append_within` when promoted, extended `ll_str_promo` across dead-slot clears on `st.place` (plus `mrk_addr_raw` rejection), extended `ll_buf_promo` across `push_slice`/`append_within`/`size`, `avant_array_fill_*`, and pure-value leaf calls (flushing via `local_addr` and requiring a GC frame slot), and added direct `ll_simd_load` interception for `@target_feature` callers.
* Invariant `Array.size` hoisting & non-null loop headers (`compiler/llvm/emit_gc.av`, `compiler/llvm/emit_core.av`, `compiler/mir/heads.av`, `compiler/mir/loops.av`, `compiler/mir/rows.av`): promoted fixed-size `Array` parameter lengths into entry-block SSA (`ll_arr_sz_promo`) across non-`Array` calls (including `avant_buf_push_*` and memoized bounded-depth helpers), skipped redundant `a != null` branches when hoisting loop headers of non-nilable `Array` parameters in `heads.av`, and registered `avant_simd_` as pure in MIR loop/row analyses.

### Changed

* Full benchmark tables in `BENCHMARKS.md` and `README.md` are retained from v0.77.0 in this release; the next full cross-language benchmark run will follow after the remaining pure-Avant standard library migrations land.
* Verification summary: added dedicated regression suites for `std.simd`, `std.http_parse`, `Buf` bulk/within ops, and promoted `String`/`Buf`/`Array.size` paths plus `@target_feature` refusal fixtures (280 Avant test suites, 31,561 tests), verified with byte-identical bootstrap fixed point (`C' = D'`), `AVANT_CHECK_VERDICTS=1`, ASan/UBSan/TSan, GC verify/stress, and `qemu-x86_64 -cpu Nehalem` portability checks.
* The compiler is built from v0.77.0.

## 0.77.0 - 2026-12-16

### Added

* `std.msgpack` (`lib/std/msgpack.av`): pure-Avant MessagePack streaming encoder (`Packer`, writing directly into `Buf`), zero-copy streaming decoder (`Unpacker`, with UTF-8 validation, exact IEEE-754 `float32`/`float64` decoding, and iterative depth-bounded `skip`), and bounded GC-managed DOM parser (`parse` / `Node` with byte, node-count, and nesting-depth caps), with zero C dependencies.
* `std.lz4` (`lib/std/lz4.av`, `runtime/avant_lz4.c`, `runtime/third_party/lz4/`): standard LZ4 frame (`compress`, `decompress`) and raw block (`compress_block`, `compress_block_hc`, `decompress_block`) compression backed by vendored `lz4/lz4` v1.11.1 (`lib/` only, BSD-2-Clause), linked on demand with strict `max_size` decompression caps (`9.7×` faster than `std.zlib` on 1 MB payloads).
* `std.digest` (`lib/std/digest.av`, `runtime/avant_digest.c`, `runtime/third_party/xxhash/`, `runtime/third_party/blake3/`): added `xxh3_64`, `xxh3_64_seeded`, `xxh3_128`, `xxh3_128_hex` (vendored `xxHash` v0.8.3, ~16.7 GB/s) and `blake3`, `blake3_hex`, `blake3_keyed`, `blake3_derive_key` (vendored `BLAKE3` 1.8.9, baseline SSE2 + portable C11 fallback, ~1.06 GB/s, with secret state wiping and NUL-safe context strings).

### Performance

* Float-to-string (`runtime/avant_str.c`, `runtime/avant_buf.c`, `runtime/third_party/zmij/`): replaced the vendored `yyjson` Schubfach excerpt (`f64_to_dec.h`) with the vendored `vitaut/zmij` pure-C11 port (`1.50×` faster on `avant_fmt_float_text` and `5.94×` faster on `zmij_write_fixed` vs `snprintf`, verified 0 diffs across 1M random IEEE-754 bit patterns), and normalized negative NaN to `"nan"` in `avant_str_fmt_float` and `avant_buf_push_fmt_f`.
* Integer/float formatting fast paths (`runtime/avant_io.c`, `compiler/prelude_src.av`): switched `avant_out_i64`/`avant_out_u64` to the 200-byte two-digit `avant_fmt_u64` table and added a zero-allocation shift/mask fast path in `__avant_digits` for power-of-2 bases (2, 8, 16).
* LLVM `Buf.push_byte` register promotion (`compiler/llvm/emit_core.av`, `compiler/llvm/emit_gc.av`, `compiler/llvm/emit.av`): promoted `size`, `cap`, and `data` header fields of `push_byte`-only `Buf` locals into registers across tight loops (`Serialize::Varint` 2.559 s → 2.245 s, −12.3%, now below 2.0× C; `Serialize::MsgPack` 1.882 s → 1.863 s).
* Garbage collector & array slicing (`runtime/avant_gc_collect.c`, `runtime/avant_gc_alloc.c`, `runtime/avant_gc_internal.h`, `runtime/avant_array.c`): added prospective pre-LOS collection (`gc_maybe_collect_large`) and capped young-generation growth on small mature heaps (`Text::AhoCorasick` peak RSS 60.7 → 25.1 MB, −58.6%, time 1.635 s → 1.575 s; `Db::BTree` RSS −20.8%; `Graph::MST` RSS −13.2%); lowered GC card size from 256 B to 64 B (`CARD_SHIFT = 6`, one cache line) and deferred `avant_array_slice_at` trap-site writes to the cold bounds-error branch (`Service::LargeHeap` 4.945 s → 4.801 s, −2.9%; Valk GC 0.548 s → 0.531 s, −3.1%, Scenario 3 −7.8%). Tradeoff note: pre-LOS collection triggers extra full collections when large buffers are overwritten while live (`Template::Regex` 1.217 s → 1.420 s and `Template::Parse` 1.112 s → 1.206 s; both still win against all reference languages); removing the pre-LOS mature trigger recovered `Template::Parse` to 1.111 s but regressed `Text::AhoCorasick` RSS back to 43.2 MB (+72%), so the memory-saving behavior was retained.

### Changed

* Full release benchmark results (`BENCHMARKS.md`, `README.md`): LangArena 50 tasks in 80.696 s (37/50 wins, up from 36/50 in v0.76.0; 24.2 MB average peak RSS; 12.955 s total compile time; 1.71×–3.86× faster than C, Rust, Crystal, and Go); 52-task held-out second half in 84.235 s (down from 84.550 s in v0.76.0; 44.4 MB average peak RSS; 13/52 wins, up from 12/52; 164.931 s combined across all 102 tasks, 1.38×–2.63× faster than the five references; 16.26 s compile time); HTTP/WebSocket at 348,867 req/s (A8), 4,169,783 req/s (16-pipelined, `ulimit -n 65536`, 4.2 MB RSS), and 78,054 msg/s WS; Valk GC 0.531 s (`--release`, 85.7 MB RSS); `std.sqlite` 347 ms; `std.tls` 1,127 ms.
* Verification summary: added dedicated regression suites for pre-LOS GC sizing, integer/float formatting and negative-NaN normalization, `Buf.push_byte` register promotion, 64-byte card marking and `Array.slice`, `std.msgpack`, `std.lz4`, and `std.digest` XXH3/BLAKE3 (277 Avant test suites, 31,403 tests; plus 12 ecosystem suites, 1,188 tests), verified with byte-identical bootstrap fixed point (`C' = D'`), ASan/UBSan/TSan, and GC verify/stress runs.
* The compiler is built from v0.76.0.

## 0.76.0 - 2026-12-16

### Performance

* Lock-free buffered `Channel(T)` ring coordinator (`runtime/avant_task.c`, `lib/std/sync.av`): replaced the mutex-locked ring path on buffered `Channel(T)` with a GC-managed lock-free atomic ring buffer (`AvantRing`) backed by a 256-entry wait-bucket table, removing 89 net lines from `lib/std/sync.av` while cutting `Conc::WorkerPool` by 39.1% (2.040 s → 1.243 s, fastest of all 6 languages) and `Conc::Pipeline` by 27.9% (3.186 s → 2.296 s).
* MIR loop versioning, bounds hoisting, and branchless logical lowering (`compiler/mir/loops.av`, `compiler/mir/lower_expr.av`, `compiler/mir/lower_arr.av`, `compiler/mir/lower_sort.av`): hoisted affine loop-invariant index expressions (up to 11 `LvExpr` nodes) and bounded `Int.clamp` intervals out of hot loops (`Sim::Heat` 2.497 s → 1.432 s, −42.7%; `Image::Convolve` 3.114 s → 1.648 s, −47.1%); added pointer-selected merge steps for `>16 B` aggregate `Array.sort` (`Sort::Records` 3.064 s → 1.974 s, −35.6%); lowered pure non-trapping `&&`/`||` chains to branchless `and`/`or` (`Geom::ConvexHull` branch misses −73.6%, wall time 1.877 s → 1.656 s, −11.8%); and unpacked branchless `mop_and` loop headers in `loops.av` with two-pointer loop versioning prioritized first (`Sort::Merge` 2.476 s → 2.203 s, now fastest of all 5 languages).
* LLVM codegen and runtime fast paths (`compiler/llvm/emit.av`, `compiler/llvm/emit_gc.av`, `runtime/avant_gc_internal.h`, `runtime/avant_gc_remset.c`, `runtime/avant_gc_sticky.c`, `runtime/avant_hash.c`): inlined `Buf.push_byte`, `Array.push`/`pop`, `avant_str_eq`/`avant_str_cmp` fast paths, and `AVANT_FLAG_CARD_ALL` write-barrier skips with a single merge-entry barrier, and split `Hash` in-place compaction (`can_compact_in_place`) by entry layout (`Map::IntChurn` peak RSS −30.7%).

### Changed

* Full release benchmark results (`BENCHMARKS.md`, `README.md`): LangArena 50 tasks in 80.599 s (36/50 wins, up from 35/50 in v0.75.0; 25.7 MB average peak RSS; 11.989 s total compile time; 1.71×–3.86× faster than C, Rust, Crystal, and Go); 52-task held-out second half in 84.550 s (down from 90.537 s in v0.75.0, −6.6%, 44.9 MB average peak RSS, 12/52 wins, now #1 overall ahead of C Clang 89.566 s and Rust 89.639 s; 165.149 s combined across all 102 tasks, 1.38×–2.62× faster than the five references; 14.68 s compile time); HTTP/WebSocket at 352,018 req/s (A8), 4,167,597 req/s (16-pipelined, 4.2 MB RSS), and 79,909 msg/s WS; Valk GC 0.548 s (`--release`, 85.9 MB RSS); `std.sqlite` 353 ms; `std.tls` 1,085 ms.
* Verification summary: added dedicated regression suites for inline string comparison, lock-free buffered channels, large-aggregate sort, branchless logical lowering, and `mop_and` loop-header versioning (270 Avant test suites, 31,231 tests; plus 12 ecosystem suites, 1,188 tests), verified with byte-identical bootstrap fixed point (`C' = D'`), `AVANT_CHECK_VERDICTS=1`, ASan/UBSan/TSan, and GC verify/stress runs.
* The compiler is built from v0.75.0.

## 0.75.0 - 2026-12-15

### Security

* Filesystem, FFI, TLS, runtime, and ecosystem driver hardening (`runtime/avant_sys.c`, `runtime/avant_io.c`, `runtime/avant_cov.c`, `runtime/avant_gc_collect.c`, `runtime/avant_gc_safepoint.c`, `runtime/avant_task.c`, `compiler/checker/register.av`, `lib/std/tls.av`, and ecosystem drivers `avant-redis`, `avant-nats`, `avant-mongo`, `avant-alumna`): stripped trailing `/` before `lstat`/`unlink`/`open(..., O_NOFOLLOW)` in `fs.remove_dir_all` and `avant_fs_remove_tree` so `link/` cannot traverse symlinks to delete target directories; rejected Avant structs containing `fn(...)` fields at C `lib fun` boundaries (preventing null-callback `SIGSEGV`); tightened HTTPS `Transfer-Encoding` parameter parsing (`chunked; ...`) and RFC 9110 `tchar` HTTP method/header validation in `std.tls`; opened runtime coverage and diagnostic file descriptors with `O_CLOEXEC`; and hardened the ecosystem drivers against `SIGPIPE` on closed sockets (`MSG_NOSIGNAL`), RESP3 attribute-frame desync, `ClusterClient.pipeline` pre-validation, NATS connect URL CRLF/quote/control-byte injection, closed-client derived-handle bypasses in `avant-mongo`, oversized `Forwarded` proxy-header rate-limit bypasses, and SQLite 500 internal error leaks in `avant-alumna`.

### Fixed

* Compiler frontend, resolver, checker, stdlib, and CLI reliability (`compiler/lexer.av`, `compiler/parser.av`, `compiler/expand.av`, `compiler/type.av`, `compiler/resolve.av`, `compiler/loader.av`, `compiler/checker.av`, `compiler/checker/`, `compiler/mir/lower_generic.av`, `compiler/pipeline.av`, `compiler/test_cmd.av`, `lib/std/testing.av`, `runtime/avant_io.c`): completed a 53-cell reliability and security audit delivering 34 empirically reachable fixes (1 Critical, 11 High, 18 Medium, 4 Low; 30 clean cells, 1 disproved false positive) — including injective `owned_symbol_key` constructor keys preventing cross-module constructor type confusion (`a.b::Box` vs `a__b::Box`), UTF-8 char literal bounds, postfix struct-literal qualifier validation, `while ... else` jump validation, lexical `quote` hygiene, canonical symlink/parent-segment loader deduplication, atomic `ProbeState` generic-instantiation rollback, unified `arg_fits_param` overload ranking, `vis_mod_override` interface bound checks, `Void`-union bare tail returns, owner-module `InitStoreCtx` restriction, `std.testing` parallel-name `\r`/`\0` validation, leading-`-` C source path guarding, relative `TMPDIR` canonicalization, and JUnit XML control-byte escaping.

### Changed

* Regression test organization (`tests/cases/`): shortened and organized 77 long regression test filenames (max path length reduced from 80 to 44 characters across 18 domain prefixes) via pure `git mv` renames with zero logic, assertion, or tooling changes.
* Verification summary: verified across 263 Avant test suites (31,111 tests) and 12 ecosystem test suites (1,188 tests) — 275 suites and 32,299 combined tests — with byte-identical bootstrap fixed point (`C' = D'`), clean `AVANT_CHECK_VERDICTS=1`, ASan/UBSan/TSan, and GC verify/stress runs. Scheduled CI tooling/test-gap triage items (#337, #338, #339; 0 live compiler/runtime bugs) remain deferred for separate follow-up.
* Full release benchmark baseline (`BENCHMARKS.md`, `README.md`): LangArena 50 tasks in 81.153 s (35/50 wins, 25.7 MB average peak RSS, 11.898 s total compile time; +0.26% runtime vs. v0.71.0); added the 52-task held-out second half (90.537 s Avant vs. 89.566 s C Clang, 89.639 s Rust, 91.268 s C GCC, 116.457 s Crystal, 121.751 s Go; 171.690 s combined across all 102 tasks, 1.32×–2.52× faster than the five references; 14.679 s compile time); HTTP/WebSocket at 350,040 req/s (A8), 4,133,970 req/s (16-pipelined, 4.2 MB RSS), and 77,124 msg/s WS; Valk GC 0.548 s (`--release`, 85.9 MB RSS); `std.sqlite` 348 ms; `std.tls` 1,089 ms (bulk 176 ms).
* The compiler is built from v0.74.0.

## 0.74.0 - 2026-12-14

### Fixed

* Concurrency, immutability, and type-system soundness (`compiler/ast.av`, `compiler/checker.av`, `compiler/checker/`, `compiler/resolve.av`, `compiler/parser.av`): closed isolation bypasses across `spawn`, `Mutex.with`, `const class`, handle classes, and startup `const` declarations; replaced string-based location identity keys with AST node identity and packed integer defer scope keys (eliminating comptime/macro collisions); fixed same-module out-of-body `fn (me: T) initialize(...)` constructors and prevented cross-module `initialize` methods from hijacking `T.new(...)`; and hardened deferred container/tuple/lambda inference, transactional speculative overload rollback (`ProbeState`), recursive union cycle guards, cross-module generic bound and `Hash` key replay, owner-module visibility for `equals`/`hash`/`to_s`/type methods, and late opt-in visibility propagation.
* MIR lowering, CLI, tooling, and standard library (`compiler/mir/`, `compiler/loader.av`, `compiler/pkg.av`, `compiler/test_cmd.av`, `lib/std/sync.av`, `lib/std/testing.av`, `.github/workflows/scheduled.yml`): guarded builtin MIR dispatch (`e.resolved.size == 0`) against user-defined symbol shadowing and closed leaving-control-flow lowering edge cases; normalized relative `./` path joins across the loader, package manager, and test runner; fixed nilable `std.sync.Callback(T?)` handling and `std.testing` subprocess environment isolation; updated checked-verdicts MIR dump tests; and added a default-branch fallback to the scheduled CI workflow when `refactor/language` is absent.

### Changed

* Compiler simplification and organization (`compiler/checker.av`, `compiler/checker/`, `compiler/parser.av`, `compiler/mir/lower_block.av`, `compiler/ast.av`): removed ~1,300 net lines of duplicated compiler code by unifying pending-spawn branch and inline-block scope tracking, deferred argument fixed-point inference, method-lookup helpers, `initialize` store-checker walkers (`InitStoreCtx`), multi-hop type-alias unwrapping (`walk_alias_chain`), parser postfix/`.new`/for-loop/tuple/range helpers, and MIR value-block tail lowering (`lower_value_tail`), verified across 256 test suites (31,021 tests) with byte-identical bootstrap fixed point and clean ASan/UBSan/TSan and GC verify/stress runs.
* The compiler is built from v0.73.0.

## 0.73.0 - 2026-12-09

### Security

* HTTP, WebSocket, regex, crypto, and bindgen hardening (`runtime/http/http_client.c`, `runtime/http/ws_client.c`, `lib/std/http.av`, `runtime/avant_re.c`, `runtime/avant_digest.c`, `tools/bind.c`): copied the GC-managed Unix socket path into C memory before entering `avant_gc_native_begin()` in `avant_http_fetch` (eliminating a moving-GC use-after-free in `http.request_unix`); charged `len + sizeof(WsClientMsg)` against `WS_CLIENT_INBOX_MAX` and failed/closed the socket on overflow in `ws_client.c` (blocking 0-byte-frame memory exhaustion); added `Transfer-Encoding` to `is_managed_header` in `lib/std/http.av`; threaded explicit pattern length (`avant_str_n`) through `avant_re.c` (eliminating embedded-NUL truncation and regex cache collisions); trapped on OOM in `avant_crypto_pbkdf2_hmac_sha256` instead of returning an empty key; and hardened `tools/bind.c` against `ConstantArray` integer overflow, negative libclang layout error codes, and header-filename newline injection.

### Fixed

* GC, finalizers, and task runtime (`runtime/avant_gc_collect.c`, `runtime/avant_gc_alloc.c`, `runtime/avant_task.c`): fixed a use-after-free / crash in `gc_finalizers_young_sweep()` for finalized young large objects (`h->flags & AVANT_FLAG_YOUNG` instead of `avant_is_young(f->obj)`); isolated finalizer callbacks inside `avant_task_recover_call` with `avant_task_cb_enter`/`avant_task_cb_leave` so trapping finalizers never leak `gc_fin_running` or abort unrelated tasks; rooted `arg` and `handle` across `ensure_pool()` in `avant_spawn_h()`; re-read `g_avant_shared` after safepoint, world-lock, and `gc_maybe_collect()` in `avant_alloc()`; and stopped on OOM in `avant_gc_finalizer_add()`.
* Compiler, MIR, and LLVM soundness (`compiler/type.av`, `compiler/checker.av`, `compiler/checker/facts.av`, `compiler/checker/spawn.av`, `compiler/checker/register.av`, `compiler/expand.av`, `compiler/mir/fresh.av`, `compiler/mir/verify_gc.av`, `compiler/mir/loops.av`, `compiler/mir/lower_agg.av`, `compiler/mir/lower_arr.av`, `compiler/mir/lower_expr.av`, `compiler/mir/upsert.av`, `compiler/llvm/emit.av`, `compiler/llvm/emit_gc.av`): made `mangle_ty` injective for nested compound types (`mangle_ty_arg`), eliminating generic monomorphization collisions such as `Array(Int)?` vs. `Array(Int?)`; walked `e.parts`, `s.pre`, and `s.target` in bounds-check-elimination walkers; closed `const class` implicit-field immutability bypasses, `local_fn_escapes_expr` interpolation bypasses, `lam_assigns_name_expr` bare method calls, and `check_handle_classes` generic/nested-init gaps; fixed missing-return checks on tail `defer` and `break` inside `switch`/`??`; validated FFI C callback union/opaque/C-layout types; preserved `for_kind`/`step` and fixed hygiene/splices in `quote`; fixed a missing write barrier on mature objects after a `nil` field store (`h.a = nil; h.b = young`); linked lazy GC frames before `avant_blocking_begin` so live locals stay rooted across blocking FFI calls; rejected wrapping `&+` on 32-bit integers or steps > 1 in loop versioning; reloaded array buffers and re-checked bounds/freeze after evaluating the RHS in `arr[i].field op= rhs`; checked `const` arrays in compound index assignment; completed `mir_has_switch` expression traversal; and disabled speculative trap-path hash upsert in shared modules.
* Expanded `tests/cases/test_security_hardening.av` with regression coverage for young large-object finalizers, trapping finalizer isolation, mature `nil`-then-`young` write barriers, generic mangling, compound struct-element and `const`-array assignments, interpolation bounds-check elimination, wrapping `&+` loop versioning, and embedded-NUL regex patterns (verified clean under ASan+LSan, UBSan, TSan, `AVANT_GC_VERIFY=1`, and `AVANT_GC_STRESS=1`).

### Changed

* Performance verification: a 50-task LangArena verification run confirmed parity with v0.71.0 (80.715 s vs. 80.941 s, -0.28%, geometric mean 0.9955×, peak RSS +0.09%, 0 checksum failures); published full multi-suite benchmark tables in `README.md` and `BENCHMARKS.md` remain at the v0.71.0 full release run.
* The compiler is built from v0.72.0.

## 0.72.0 - 2026-12-09

### Security

* Toolchain, package manager, and binary hardening (`compiler/manifest.av`, `compiler/pkg.av`, `compiler/pipeline.av`, `compiler/llvm/driver.av`, `runtime/avant_io.c`, `runtime/build.sh`): restricted `[c] flags` `-f*` options to an explicit allowlist; validated `[package] name` and `--lib` names (`pkg_lib_name`) and passed linker flags as an array (`linker_flags_arr`) instead of whitespace-splitting; escaped `git` URLs and control characters in `avant.lock`; passed `-c core.hooksPath=/dev/null` and `--` argument separation to `git` and blocked transitive local filesystem paths from remote dependencies; added `realpath`-based containment checks (`avant_fs_path_inside`) for package C sources and includes; and enabled PIE, full RELRO, and non-executable stack (`-pie -Wl,-z,relro,-z,now -Wl,-z,noexecstack`) on compiled binaries (plus hardening flags for `avant-bind` and package C builds).
* Network, HTTP, WebSocket, and TLS hardening (`lib/std/tls.av`, `lib/std/http.av`, `runtime/avant_ssl.c`, `runtime/avant_net.c`, `runtime/http/http_client.c`, `runtime/http/ws_client.c`): rejected conflicting `Content-Length` + `Transfer-Encoding` headers, duplicate `Content-Length`, invalid `Transfer-Encoding` tokens, CRLF/control characters in `HttpsReply.content_type`, and out-of-range HTTP statuses; enforced RFC 6455 masking, RSV=0, control-frame rules, opcode validation, strict UTF-8 in `WssConn.recv_text`, IPv6 `Host` bracketing, and port/timeout bounds in `std.tls`; rejected embedded NUL bytes in `avant_ssl.c`, fixed clearing accepted-socket handshake timeouts (`set_sock_timeout(cfd, 0)`), and added a 30 s handshake timeout to `avant_ssl_server_starttls`; required `lstat` + `S_ISSOCK` before unlinking in `avant_net_unix_listen`; capped `WsClient` inbox size at 64 MiB and removed the insecure `rand()` fallback in `ws_client_random`; and hardened `http.request_unix` URL and managed-header checks.
* Filesystem, parsers, compression, process, and SQLite hardening (`lib/std/fs.av`, `runtime/avant_sys.c`, `runtime/avant_io.c`, `runtime/avant_zlib.c`, `runtime/avant_json.c`, `runtime/avant_sqlite.c`): replaced symlink-following `fs.remove_dir_all` with an `O_NOFOLLOW | O_DIRECTORY | O_CLOEXEC` implementation (`avant_sys_remove_dir_all`); blocked path traversal in `fs.temp_file` (`mkostemp(..., O_CLOEXEC)`); locked `avant_env_mu` across `env_unset`, `temp_dir`, and `temp_file`; heap-allocated `walk_dir` buffers to avoid stack overflow on deep trees; fixed `fs.append_bytes` errno reporting; added `O_CLOEXEC` to `open_file` and `avant_fs_copy`; clamped `avant_zlib_gzip_uncompress` buffer capacities and `avail_out` chunks; guarded `avant_json.c` pool allocation against size overflow; and rejected embedded NUL bytes in `std.sqlite` `open`, `exec`, and `prepare`.

### Fixed

* Compiler, MIR, and LLVM soundness (`compiler/checker/facts.av`, `compiler/checker/spawn.av`, `compiler/mir/loops.av`, `compiler/mir/lower.av`, `compiler/mir/lower_arr.av`, `compiler/llvm/emit_gc.av`, `compiler/llvm/emit_core.av`): required small literals in `bound_cont_of` so `xs.size + extra` cannot elide bounds checks; invalidated `nn_var`/`sv_var`/`bv_var`/`cs_var` across branch/loop assignments while soundly preserving `nn_var` for monotonically incremented loop variables (`body_ivar_inv_ok`); fixed `expr_nonneg` subtraction, `cap_after_assign` overflow bound, `Buf.consume` shrinking, and `mir_lv_keeps_sizes`; closed `const class` + `Mutex.with` unfrozen collection escape; froze nilable and enum-ADT-wrapped collections across `spawn`; reloaded sequence element pointers after evaluating the RHS in compound index assignments (`xs[i] += rhs`); removed unsound `!invariant.load` on moving-GC `AvantStrView.base`; and fixed `mlk_cunion` TBAA field offsets.
* Runtime, GC, and concurrency (`runtime/avant_gc_collect.c`, `runtime/avant_gc_los.c`, `runtime/avant_gc_safepoint.c`, `runtime/avant_task.c`, `runtime/avant_io.c`, `runtime/avant_sys.c`, `runtime/avant_str.c`, `runtime/avant_array.c`): saved and cleared `gc_thread.los_nozero` and re-synced thread allocation state across pending finalizers (and gated LOS `nozero` on `AVANT_TYPE_BYTES`); waited for `!avant_gc_requested` before unregistering a `GC_NATIVE` thread and removed async-signal-unsafe calls from `avant_gc_native_begin_signal`; fixed the `-DAVANT_CHAOS` build, guarded `tile_cache_init` with `pthread_once`, rooted `ctx` across `ensure_pool()` in `avant_parallel_for`, and switched `avant_gate_wait_timeout` to `avant_gc_cond_timedwait`; rooted `name`/`value` across `avant_env_mu`; guarded `split_limit` against count overflow; and added an OOM-safe chunked swap fallback in `avant_array_reverse`.
* Added `tests/cases/test_security_hardening.av` and wired it into `SAN_THREAD_TESTS` (`tools/san-suite.sh`), verified clean under ASan+LSan, UBSan, TSan, `AVANT_GC_VERIFY=1`, and `AVANT_GC_STRESS=1`.

### Changed

* Performance verification: a 50-task LangArena verification run confirmed parity with v0.71.0 (80.74 s vs. 80.94 s, -0.25%, geometric mean 0.9991×, peak RSS -0.11%, 0 checksum failures); published full multi-suite benchmark tables in `README.md` and `BENCHMARKS.md` remain at the v0.71.0 full release run.
* The compiler is built from v0.71.0.

## 0.71.0 - 2026-12-09

### Fixed

* Compiler and MIR soundness (`compiler/array_verbs.av`, `compiler/checker.av`, `compiler/checker/receiver.av`, `compiler/checker/spawn.av`, `compiler/mir/lower_agg.av`, `compiler/mir/lower_ffi.av`, `compiler/mir/rows.av`, `compiler/mir/runs.av`, `compiler/mir/runtime.av`, `compiler/receiver_writes.av`, `runtime/avant_str.c`): made inline-array `.to_s()` GC-safe (`avant_str_alloc_uninit` + `avant_str_copy_bytes`, eliminating interior-pointer GC roots and moving-GC use-after-free); registered `Array.truncate` in `array_verb_row` (`av_shrinks`) so bounds-check elimination, freeze, and const checks account for shrinking; unwrapped inline-array `ex_index` places in receiver-write, freeze, for-copy, and `const class` checks; excluded callback-invoking `avant_hash_*_uk` from `rw_call_keeps_fields`; fixed stale destination eviction in `rn_str_reuse`; and refused escaping inline-array field reads on `class`/`struct` while preserving `carray_ok` for implicit fields.
* Runtime, GC, and concurrency (`runtime/avant_array.c`, `lib/std/sync.av`, `runtime/http/ws_server.c`, `runtime/avant_gc_collect.c`, `runtime/avant_gc_verify.c`, `runtime/avant_gc.h`, `runtime/avant_task.c`, `runtime/avant_str.c`): fixed an infinite loop in `array_grow` when growing a 1-element `64 B–512 B` array; fixed permanent rendezvous `Channel` deadlock on timed-out `send` and lost wakeups on buffered `send` timeout races; resolved `AvantStrView` via `avant_str_bytes` in all four WebSocket send/close paths; fixed the `gc_fin_pending` data race, `gc_proof_break` ordering/overwrite handling, and `stress_now` clearing across finalizers; reconciled `gc_verify_remembered` with `from_mature = 1`; saved and restored `g_bpin_n` in `AvantRecover`/`recover_end` so traps inside `std.ffi.with_buf_bytes` do not leak GC pins; clamped `avant_gate_wait_timeout` `ms` against `time_t` overflow; and guarded `avant_str_cmp` byte-swaps for big-endian portability.
* FFI and standard library hardening (`lib/std/net.av`, `runtime/avant_net.c`, `runtime/avant_io.c`, `lib/std/ffi.av`, `runtime/avant_buf.c`, `runtime/avant_ssl.c`): removed `blocking` from `avant_net_{write_bytes,read_bytes,read_into}` so GC operations no longer run inside `GC_NATIVE` mode; clamped `poll()` timeouts in `avant_net.c`; added integer-overflow and NULL guards in `avant_ffi_argv_*`, `avant_ffi_c_str_*`, `bytes_read_check`, `avant_buf_fill_appends`, and `avant_buf_copy_ranges`; panicked on OOM in `CArgv.initialize`; and required a non-empty `host` in `avant_ssl_starttls` when `!insecure`.
* Scheduled CI, sanitizers, fuzzing, and tests (`.github/workflows/scheduled.yml`, `tools/soak/verdict.py`, `tools/scheduled.sh`, `tools/heap-matrix.py`, `tools/san-suite.sh`, `tools/instruments.sh`, `tests/fuzz/bytes_buf/`, `tests/fuzz/ffi_gc/`, `tests/cases/test_reliability_hardening.av`): fixed soak warm-up scaling and bumped default `SOAK_HOURS` to `0.5`; added `LETTERS_SEED` fallback and `pairs.tsv` backup-killed filtering to scheduled mutant campaigns; spread `atomic_partners` peak allocations across all rounds so ThreadSanitizer covers `gc_note_peak`/`avant_gc_stats` races; expanded `SAN_THREAD_TESTS` and `tools/instruments.sh` `thread:` triggers; added `bytes_buf` and `ffi_gc` fuzz targets; and added a dedicated reliability hardening regression suite.

### Changed

* Documentation and benchmark reporting (`README.md`, `BENCHMARKS.md`, `tools/bench-report.py`): cleaned stale claims and contradictions in `README.md` and `BENCHMARKS.md`, and updated `tools/bench-report.py` to recalculate and verify all LangArena headline multiplier columns (`time × Avant`, `peak memory × Avant`, and `time, geometric mean × Avant`) in both `README.md` and `BENCHMARKS.md`.
* Release benchmarks: LangArena 50/50 (3-round median) **80.941 s** (35/50 wins, 0.91× median vs. best non-Avant, max **1.33×**; **25.66 MB** avg peak RSS; **11.716 s** total compile time), HTTP Method B **4,149,705 req/s** (peak 4,291,401), HTTP Method A8 **351,017 req/s**, WebSocket **79,105 msg/s** (4.9 MB peak RSS, peak round 86,066), Valk GC peak RSS **85.9 MB**, `std.sqlite` **348 ms**, `std.tls` **1,081 ms** (down from 1,085 ms).
* The compiler is built from v0.70.0.

## 0.70.0 - 2026-12-08

### Added

* Borrowed C string views in `std.ffi` (`lib/std/ffi.av`, `runtime/avant_io.c`, `tests/cases/test_perf_primitives.av`, `README.md`): added `ffi.c_str_len(p)`, `ffi.c_str_eq(p, s)`, `ffi.c_str_eq_n(p, len, s)`, and `ffi.c_str_starts_with(p, prefix)` for zero-allocation inspection and comparison of NUL-terminated and length-delimited C strings before copying into an Avant `String`.

### Changed

* `std.sync.Channel` single-waiter wakeups (`lib/std/sync.av`): switched buffered `send`, `try_send`, `recv`, and `try_recv` to `avant_gate_signal` whenever only one side is waiting (falling back to `avant_gate_broadcast` only if both senders and receivers are simultaneously waiting), avoiding thundering-herd wakeups.
* Compiler emission memory hygiene (`compiler/llvm/emit_core.av`, `compiler/llvm/emit_gc.av`): cached `"%t0".."%t511"` SSA temporary names in `LlEmit.tmp()` and hoisted `ll_shadow_plan` scratch arrays (`k` and `reads`, reused via `Array.truncate(0)`) out of per-block loops.
* Release benchmarks: LangArena 50/50 (3-round median) **80.621 s** (35/50 wins, 0.91× median vs. best non-Avant, max **1.33×**; **25.62 MB** avg peak RSS down from 25.65 MB; **11.703 s** total compile time), HTTP Method B **4,130,928 req/s** (peak 4,239,067), HTTP Method A8 **350,349 req/s**, WebSocket **77,831 msg/s** (4.9 MB peak RSS, peak round 87,317), Valk GC whole process **0.553 s** (85.9 MB peak RSS), `std.sqlite` **348 ms** (down from 352 ms), `std.tls` **1,085 ms** (down from 1,108 ms). Generated LangArena code is unchanged from v0.69.0.
* The compiler is built from v0.69.0.

## 0.69.0 - 2026-12-08

### Changed

* Compiler and LLVM codegen optimizations (`compiler/llvm/emit.av`, `compiler/llvm/emit_gc.av`): emitted `noalias nonnull align 8` return attributes on fresh-allocating runtime constructors (`avant_alloc`, `avant_alloc_unzeroed`, `avant_buf_new`, `avant_buf_new_filled`, `avant_hash_new`) and `nonnull align 8` on `@__avant_alloc_slow`, eliminating redundant null checks and header reloads in `Array.push`/`Array.pop` hot loops; emitted plain `load i32` instead of `load atomic i32 monotonic` for array capacity checks in single-threaded modules.
* Runtime memory efficiency (`runtime/avant_array.c`): scoped `array_grow` to use 1.5× capacity growth in the `64 B–512 B` small-array band (in addition to `>= 4 MB`) while keeping 2× growth in `512 B–4 MB`, cutting peak RSS across adjacency-list and small-collection workloads (`Graph::BFS`/`DFS`/`AStar` `-8.5` to `-11.3 MB` each) without slowing medium-array growth.
* Release benchmarks: LangArena 50/50 (3-round median) **80.497 s** (down from 82.290 s in v0.68.0, **-2.18%**; **35/50 wins**, **0.90×** median vs. best non-Avant, max **1.33×** down from 1.39×; **25.65 MB** avg peak RSS down from 26.50 MB; **11.703 s** total compile time down from 11.729 s), HTTP Method B **4,165,353 req/s** (peak 4,202,975), HTTP Method A8 **349,244 req/s**, WebSocket **79,246 msg/s** (4.9 MB peak RSS, peak round 86,526), Valk GC whole process **0.551 s** (85.9 MB peak RSS), `std.sqlite` **352 ms**, `std.tls` **1,108 ms**. Minor tradeoff from `64 B–512 B` 1.5× small-array growth: `Etc::Words` shifted `1.341 s → 1.383 s` (+0.042 s, still beats C), outweighed by `-42.5 MB` total RSS and `-1.793 s` total runtime across LangArena.
* The compiler is built from v0.68.0.

## 0.68.0 - 2026-12-08

### Added

* Inline fixed-size array fields `T[N]` on `class` and `struct` (`compiler/parser.av`, `compiler/resolve.av`, `compiler/type.av`, `compiler/checker.av`, `compiler/mir/lower_agg.av`, `compiler/mir/lower_ffi.av`, `tests/cases/test_inline_arrays.av`): zero-initializable element types (integers, floats, `Bool`, `Ptr`, and nilable references `X?`) can now be embedded directly inside `class` and `struct` payloads with automatic zero-initialization, compile-time `.size`, bounds-checked indexing, exact GC pointer-map tracing, and automatic write barriers.
* Performance-oriented standard library primitives (`compiler/mir/lower_arr.av`, `lib/std/ffi.av`, `runtime/avant_buf.c`, `tests/cases/test_perf_primitives.av`): added `Array.truncate(n)` (inline MIR with reference-slot zeroing), `Buf.push_int(n)` and `Buf.push_float(f)` (direct formatting without temporary `String` allocation), `Bytes.read_u32_le/be(off): Int` and `Bytes.read_u64_le/be(off): UInt64`, and `std.ffi.with_buf_bytes(buf, (ptr, len) { ... })` for zero-copy pinned byte-buffer access across `blocking` FFI calls.

### Changed

* Compiler, LLVM codegen, and runtime optimizations (`compiler/llvm/emit.av`, `compiler/llvm/emit_gc.av`, `compiler/mir/lower_hash.av`, `runtime/avant_llvm.c`, `runtime/avant_array.c`, `runtime/avant_buf.c`, `runtime/avant_str.c`, `lib/std/sync.av`): inlined `Bytes.read_{u16,u32,i32,u64,i64}_{le,be}` as checked unaligned LLVM loads (`!invariant.load`, `llvm.bswap`); emitted `nonnull align 8` on reference parameters in collecting functions; deferred lazy GC frame linking into cold slow-path blocks for `Buf.push_byte`, `Array.push`, `Array.pop`, and string unview; added inline-nursery fast paths to `avant_buf_new`, `avant_buf_to_str`, `array_grow`, and `buf_grow` (with unused tail-byte zeroing); added flat-string fast paths (`str_fast_bytes`) to `avant_str_concat`, `avant_str_concat3`, and `avant_str_concat4`; added waiter-guarded wakeups (`send_waiters`/`recv_waiters`) and a direct `try_recv` fast path to `std.sync.Channel`; switched LLVM IR parsing to zero-copy `LLVMCreateMemoryBufferWithMemoryRange` with pre-sized emission buffers.
* Updated `README.md` to document `Array.truncate`, `Buf.push_int` / `Buf.push_float`, `Bytes.read_u32/u64_{le,be}`, `std.ffi.with_buf_bytes`, and `v0.68.0` benchmarks.
* Release benchmarks: LangArena 50/50 (3-round median) **82.290 s** (34/50 wins, 0.91× median vs. best non-Avant, max 1.39×, **26.50 MB** avg peak RSS down from 26.51 MB, **11.729 s** total compile time down from 11.779 s), HTTP Method B **4,177,194 req/s** (peak 4,233,336), HTTP Method A8 **350,999 req/s**, WebSocket **79,687 msg/s** (4.9 MB peak RSS, up from 75,086 msg/s), Valk GC whole process **0.547 s** (85.9 MB peak RSS), `std.sqlite` **355 ms**, `std.tls` **1,085 ms**. Intentional code-layout tradeoffs from deferred lazy GC frame linking and `nonnull` parameter attributes: `Graph::AStar` shifted `2.900 s → 3.198 s` (+0.298 s, still beats C) and `Compress::HuffEncode` shifted `1.908 s → 2.020 s` (+0.112 s), outweighed by global gains (`Graph::DFS` `3.086 s → 2.862 s` and `-3.1 s` across the broader 52-task suite).
* The compiler is built from v0.67.0.

## 0.67.0 - 2026-12-08

### Changed

* Compiler & MIR optimizations (`compiler/mir/lower_str.av`, `compiler/mir/runs.av`, `compiler/mir/rows.av`, `compiler/mir/lower_call.av`, `compiler/llvm/emit.av`, `compiler/llvm/emit_gc.av`, `runtime/avant_str.c`): lowered 3- and 4-part string interpolations to single-allocation `avant_str_concat3` / `avant_str_concat4`; fixed `rn_str_reuse` on split runs and added `llvm.expect.i1` branch-weight hints on fast-path guards; hoisted loop-invariant class fields (`Array`, `Buf`, `String`, `Hash`, `class`) before loop-index passes; elided redundant range-conversion traps on zero-extended `u8` reads and masked values; extended `nonnull align 8 dereferenceable` parameter attributes to `Array`, `class`, and `Hash` in non-collecting functions; marked slow-path runtime helpers `cold`.
* GC, memory, and runtime optimizations (`runtime/avant_gc_sticky.c`, `runtime/avant_gc_internal.h`, `runtime/avant_gc_remset.c`, `runtime/avant_array.c`, `runtime/avant_buf.c`, `runtime/avant_str.c`, `runtime/avant_task.c`, `lib/std/sync.av`, `runtime/http/ws_server.c`): skipped unremembered mature targets during young remembered-set card/field scanning (`from_mature = 1`), added conditional card marking and early-return in `avant_barrier_slot`; added inline-nursery fast paths to `avant_array_slice` and `avant_array_copy`; switched `Array` and `Buf` growth above 4 MB from 2× to 1.5×; added fast paths (`a == b`, first-byte, inline 16-byte, `bswap64`/`bswap32`) to `avant_str_eq` and `avant_str_cmp`; added exponential backoff in `gate_spin_lock` and single-atomic `gate_release` with branchless `Channel` wrap; bypassed global mutex and linear connection lookup on owner-thread WebSocket sends and upgraded incoming frame unmasking to 8-byte XOR.
* Release benchmarks: LangArena 50/50 (3-round median) **82.339 s** (34/50 wins, 0.91× median vs. best non-Avant, **26.51 MB** avg peak RSS down from 26.70 MB, **11.779 s** total compile time down from 12.036 s), HTTP Method B **4,196,595 req/s** (peak 4,213,498), HTTP Method A8 **348,457 req/s**, WebSocket **75,086 msg/s** (peak round 86,855), Valk GC whole process **0.547 s** (85.9 MB peak RSS, down from 0.552 s), `std.sqlite` **352 ms**, `std.tls` **1,090 ms**.
* The compiler is built from v0.66.0.

### Fixed

* Young GC finalizer sweep ordering (`runtime/avant_gc_sticky.c`, `runtime/avant_gc_collect.c`, `runtime/avant_gc_internal.h`, `tests/cases/test_ffi_gc_concurrency.av`): moved `gc_finalizers_young_sweep()` right after `trace_all()` and added `gc_finalizers_forward()` after `splus_evacuate()` so live finalized objects aged in place or evacuated by a young collection are never prematurely finalized.

## 0.66.0 - 2026-12-07

### Added

* Official mutation testing CLI `avant test --mutate` (`compiler/mir/mutate.av`, `compiler/mir/lower.av`, `compiler/mir/runtime.av`, `compiler/test_cmd.av`, `compiler/main.av`, `runtime/avant_io.c`): instruments comparison (`==`/`!=`, `<`/`<=`, `>`/`>=`) and arithmetic (`+`/`-`, `*`/`/`) operations in target source files with a MIR mutant schema so each test file compiles once and every mutant is evaluated via `AVANT_MUTANT_ID` at run time without inactive mutants ever trapping. Supports `--mutate-filter PAT`, `--mutate-limit N`, `--mutate-timeout S`, and `--mutate-min PCT`.
* Regression test suite (`tests/cases/test_mutate_cli.av`, 8 checks) covering 100% mutant kill on a strong test suite, surviving boundary mutant reporting (`> -> >=`), `--mutate-min` threshold enforcement, and `--mutate-limit`.

### Changed

* Updated `README.md` (`Testing` flags table, `Reports`, and `Benchmarks`).
* Release benchmarks: LangArena 50/50 (3-round median) **82.109 s** (34/50 wins, 0.90× median vs. best non-Avant, 26.70 MB avg peak RSS, 12.036 s total compile time), HTTP Method B **4,233,670 req/s**, HTTP Method A8 **347,201 req/s**, WebSocket **76,483 msg/s**, Valk GC whole process **0.552 s** (85.9 MB peak RSS), `std.sqlite` **353 ms**, `std.tls` **1,054 ms** (1.00× vs. C), Second Half 53 tasks **98.660 s** — zero regressions vs. `v0.65.0`.
* The compiler is built from v0.65.0.

## 0.65.0 - 2026-12-07

### Added

* `std.ffi` (`lib/std/ffi.av`, `runtime/avant_io.c`): added `ffi.CArgv` and `ffi.with_c_argv(args, (argv) { ... })` to project an `Array(String)` into a single-allocation C arena carrying `(count, ptrs: Ptr(Ptr(UInt8)), lens: Ptr(Int))` with NUL-terminated copies immune to GC movement across `blocking` FFI calls and automatic `defer` cleanup.
* Opt-in GC finalizers (`lib/std/gc.av`, `runtime/avant_gc_collect.c`, `runtime/avant_gc_sticky.c`, `runtime/avant_gc_internal.h`, `runtime/avant_rt.exports`, `compiler/checker/visibility.av`, `compiler/mir/lower_union.av`, `compiler/mir/runtime.av`): added `gc.finalize(obj, () { ... })` and `gc.unfinalize(obj)` as a zero-overhead-when-unused leak-prevention safety net for C-backed handles; closure environments are traced through `gc_each_runtime_root`, defrag-forwarded safely, and dead-object cleanups execute outside the stop-the-world pause after `gc_resume_world()`.
* Ownership-transferring `Channel.send` / `try_send` and `sync.Task(T)` (`compiler/checker/guard.av`, `compiler/resolve.av`): `sync.Channel.send` and `try_send` now accept freshly constructed mutable class instances or consumed local class variables (including C-handle wrapper classes) while enforcing no use-after-send; added `sync.Task(T)` as an alias for `JoinHandle(T)`.
* Regression test suite (`tests/cases/test_ffi_gc_concurrency.av`, 27 checks) covering `ffi.with_c_argv`, `gc.finalize` / `gc.unfinalize`, ownership-transferring `Channel.send` of C-handle classes, `sync.Task(T)` / `sync.Task(Void)`, and compile-time refusals.

### Changed

* Updated `README.md` to document `std.ffi`, `gc.finalize` / `gc.unfinalize`, ownership-transferring `Channel.send`, `sync.Task(T)`, and `v0.65.0` benchmarks.
* Release benchmarks: LangArena 50/50 (3-round median) **82.429 s** (34/50 wins, 0.90× median vs. best non-Avant, 26.70 MB avg peak RSS, 12.015 s total compile time), HTTP Method B **4,168,759 req/s**, HTTP Method A8 **345,780 req/s**, WebSocket **80,251 msg/s**, Valk GC whole process **0.551 s** (86.2 MB peak RSS; `--cpu=v3` **0.549 s**), `std.sqlite` **351 ms**, `std.tls` **1,109 ms**, Second Half 53 tasks **100.097 s** — zero material regressions vs. `v0.64.0`.
* The compiler is built from v0.64.0

## 0.64.0 - 2026-12-07

### Added

* Payload-carrying `enum` ADT container and protocol support (`compiler/type.av`, `compiler/checker.av`, `compiler/checker/equality.av`, `compiler/checker/clone.av`, `compiler/checker/guard.av`): payload-carrying `enum` ADTs can now be stored as `Hash(K, V)` values, compared structurally with derived `==` / `!=` (including unit variant shorthand `ev == :quit` and `:quit == ev`, recursive variants, `Array.has`, and `Hash ==`), deep-copied with derived `clone()`, and constructed directly as fresh values for `sync.Mutex.new` and `spawn` move checks.
* Extended `tests/cases/test_enum_adt.av` to 56 checks covering `Hash(String, Reply)`, derived `==` / `!=` across unit/multi-payload/recursive variants and `:shorthand`, `Array(ADT).has`, `Hash(String, Reply) ==`, deep-copy `clone()` isolation, and `sync.Mutex(Reply)` with `.clone()`.

### Changed

* `avant format` (`compiler/format.av`): continuation lines starting with `.` or `?.` are now indented one level deeper than their enclosing statement so chained method pipelines stay visually grouped.
* Manifest `[c] cflags` validation (`compiler/manifest.av`): fixed `cflags` alias entries to validate against C compiler flag rules rather than library name rules.
* Updated `README.md` (`Payload-carrying enums (ADTs)` and `Benchmarks`).
* Release benchmarks: LangArena 50/50 **82.018 s** (34/50 wins, 0.90× median vs. best non-Avant, 26.73 MB avg peak RSS, 12.034 s total compile time), HTTP Method B **4,170,741 req/s** (peak 4,215,627), HTTP Method A8 **349,626 req/s**, WebSocket **79,365 msg/s**, Valk GC whole process **0.551 s** (85.9 MB peak RSS), `std.sqlite` **353 ms**, `std.tls` **1,090 ms**, Second Half 53 tasks **100.360 s** — zero material regressions vs. `v0.63.0`.
* The compiler is built from v0.63.0.

## 0.63.0 - 2026-12-07

### Added

* Payload-carrying `enum` ADTs (`compiler/ast.av`, `compiler/type.av`, `compiler/parser.av`, `compiler/resolve.av`, `compiler/checker.av`, `compiler/checker/match.av`, `compiler/checker/places.av`, `compiler/checker/register.av`, `compiler/checker/spawn.av`, `compiler/mir/`): `enum` variants may now carry one or more typed payload values (`simple(String)`, `click(Int, Int)`), mix unit and payload variants, hold recursive payloads wrapped in an `Array` or class (`array(Array(Reply))`), define methods on `self`, mark `: Error`, cross `spawn` and `sync.Mutex` when their payloads are shareable, and destructure exhaustively in `switch` (`case click(x, y)`, wildcard `_`, or tag-only `case move`).
* Lambda `Void | Error` tail expressions (`compiler/checker/lambda.av`): lambdas returning `Void | E` may now end directly in a tail expression of type `E` or `Void | E` without requiring an explicit `return`, matching functions.
* Manifest C flags alias (`compiler/manifest.av`): `[c]` now accepts `cflags` as an alias for `flags`.
* Regression test suite (`tests/cases/test_enum_adt.av`, 29 checks) covering unit/single/multi-payload/recursive ADT enums, `:name` unit shorthand, exhaustive `switch` destructuring, ADT `Error` interpolation, lambda `Void | Error` tail expressions, `spawn` and `sync.Mutex` concurrency, and compile-time refusals.

### Changed

* Dogfooded `.is_nil()`, `.is_some()`, `!has()`, `Float64.is_nan()`, and `Float64.is_finite()` across 36 compiler and stdlib files (`compiler/`, `lib/std/json.av`).
* Updated `README.md` with a dedicated `Payload-carrying enums (ADTs)` section, lambda `Void | E` tail expression docs, and `[c] cflags` documentation.
* Release benchmarks: LangArena 50/50 **82.130 s** (34/50 wins, 0.89× median vs. best non-Avant, 26.73 MB avg peak RSS, 12.011 s total compile time), HTTP Method B **4,218,682 req/s** (peak 4,269,723), HTTP Method A8 **348,552 req/s**, WebSocket **77,113 msg/s**, Valk GC whole process **0.549 s** (86.1 MB peak RSS), `std.sqlite` **348 ms**, `std.tls` **1,051 ms**, Second Half 53 tasks **98.714 s** — zero material regressions vs. `v0.62.0`.
* The compiler is built from v0.62.0.

## 0.62.0 - 2026-12-07

### Added

* Error propagation (`compiler/type.av`, `compiler/checker.av`, `compiler/mir/lower_union.av`): postfix `?` on a union containing both `Nil` and one or more `Error` members (such as `AnyData | CodecError` or `String? | CodecError`) now propagates only the `Error` members and keeps `Nil` in the success value when the enclosing return type accepts the `Error` members without `Nil`.
* Interfaces (`compiler/ast.av`, `compiler/parser.av`, `compiler/checker/lambda.av`): interface methods may now provide default bodies (`{ ... }`) inherited by implementing types unless overridden, including on generic interfaces and late opt-ins; added `const interface` declarations requiring every implementing type to be shareable across tasks.
* `sync.Mutex.with` returns (`compiler/checker/spawn.av`, `compiler/checker/guard.av`): `const class` instances holding frozen `Array` or `Hash` fields and freshly-built local containers (`Array`, `Hash`, `Buf`, or newly constructed objects declared inside the `with` block) may now be returned directly from `Mutex.with`.
* `Void | Error` ergonomics (`compiler/checker.av`, `compiler/resolve.av`): functions returning `Void | E` may now end directly in a tail expression of type `E` or `Void | E` without requiring explicit `return`, and generic parameters bounded by `E: Error` are accepted inside `Void | E`.
* `std.testing` (`lib/std/testing.av`): added `Test.check_ok(val, name)`, `Test.check_err(val, name)` for `T | E: Error`, and `Test.check_void_ok(val, name)`, `Test.check_void_err(val, name)` for `Void | E: Error`.
* `std.json` (`lib/std/json.av`): added `json.write_escaped(buf, s)`, `json.write_value(buf, v)`, and `json.encode_value(v)` for streaming JSON string escaping and `JsonValue` serialization.
* Regression test suite (`tests/cases/test_interfaces_mutex_ergonomics.av`) covering `AnyData | Error` `?`, default interface methods, `const interface` in `spawn`, `Mutex.with` `const class` and fresh container returns, `Void | Error` tail expressions, `std.testing` result helpers, and `std.json` value/escape helpers.

### Changed

* Updated `README.md` to document `Nil`-preserving `?` on `AnyData | Error`, default interface methods and `const interface`, `Mutex.with` `const class` and fresh container returns, `Void | E` tail expressions, `std.testing` result checks, and `std.json` escape/value helpers.
* Release benchmarks: LangArena 50/50 **82.326 s** (34/50 wins, 0.89× median vs. best non-Avant, 26.72 MB avg peak RSS, 11.953 s total compile time), HTTP Method B **4,137,599 req/s** (peak 4,173,195), HTTP Method A8 **349,364 req/s**, WebSocket **75,058 msg/s**, Valk GC whole process **0.552 s** (85.9 MB peak RSS), `std.sqlite` **349 ms**, `std.tls` **1,084 ms**, Second Half 53 tasks **100.348 s** — zero material regressions vs. `v0.61.0` (`Matmul::T8` +0.120 s multi-thread variance, still winning vs. C).
* The compiler is built from v0.61.0.

## 0.61.0 - 2026-12-06

### Added

* Optional presence predicates (`compiler/checker.av`, `compiler/mir/lower_call.av`): added `.is_nil()` and `.is_some()` on any optional `T?` for concise `Bool` checks without binding the value.
* `Float64` classification and sign methods (`compiler/type.av`, `compiler/checker/builtins.av`, `compiler/mir/lower_call.av`, `compiler/llvm/emit.av`): added branchless IEEE-754 `is_nan()`, `is_infinite()`, `is_finite()`, and `copysign(y)` (`llvm.copysign.f64`).
* `std.io` (`lib/std/io.av`, `runtime/avant_io.c`): added `io.flush_stdout()` and `io.flush_stderr()` for line-delimited and piped IPC programs.
* `std.hex` (`lib/std/hex.av`): added pure-Avant hexadecimal codec (`hex.encode`, `hex.encode_upper`, `hex.decode` returning `Bytes | HexError`).
* `std.http` (`lib/std/http.av`): added `http.Response.empty(status = 204)` for body-less responses without a `Content-Type` header.
* `std.testing` (`lib/std/testing.av`): added `Test.fail(name)`, `Test.check_nil(val, name)`, and `Test.check_some(val, name)` (returning `Nil`, matching `Test.check` and `Test.check_eq`).
* Documentation (`README.md`): added a dedicated `Enum shorthand (symbols)` section and documented all `v0.60.0` and unreleased developer-facing APIs.
* `Buf` front consumption (`runtime/avant_buf.c`, `compiler/checker/builtins.av`, `compiler/mir/lower_hash.av`): added `buf.consume(n)` to discard the first `n` bytes in place while keeping unread trailing bytes without reallocating.
* `std.net` (`lib/std/net.av`, `runtime/avant_net.c`): added `net.UnixListener` (`listen`, `path`, `accept(timeout_ms = -1)`, `close`), optional `timeout_ms: Int = -1` parameter on `TcpListener.accept`, and `read_exact(n)` on both `TcpConn` and `UnixConn`.
* `std.fs` (`lib/std/fs.av`): added `fs.glob(pattern)` for single-directory `*`/`?` globbing returning sorted paths.
* Return analysis (`compiler/checker.av`): `while true` loops with no reachable `break` are now recognized as diverging, removing the need for dead trailing fallback returns.
* FFI (`runtime/avant_str.c`): guarded `avant_str_from_c` so `String.from_c(nil, 0)` and `Bytes.from_c(nil, 0)` safely return empty values without UB.
* Inline literal type propagation (`compiler/checker.av`, `compiler/checker/lambda.av`): function and method calls now propagate expected parameter types (including optionals and recursive union aliases) into inline `:name` enum array literals (`allow([:read, :write])`), heterogeneous or nested hash literals (`post("/items", ["text": "hi", "count": 1])`), and homogeneous array/hash literals targeting union-element collections.
* `std.sync` (`lib/std/sync.av`, `compiler/checker/spawn.av`): added shareable `sync.Semaphore` (`acquire`, `try_acquire`, `acquire_timeout`, `signal`, `available`) and `sync.WaitGroup` (`add`, `done`, `wait`, `wait_timeout`).
* Regression test suites (`tests/cases/test_dx_stdlib_coverage.av`, `tests/cases/test_ffi_net_ergonomics.av`, `tests/cases/test_concurrency_types_ergonomics.av`).

### Fixed

* `avant test --coverage` (`compiler/cov_report.av`, `compiler/test_cmd.av`): normalized `./` path prefixes before deduplicating `SF:` records, honored `[coverage]` `include` and `exclude` filters consistently on both terminal output and `coverage/lcov.info`, excluded external compiler stdlib files and synthetic `<...>` sources from project coverage reports, and omitted compiler-synthesized `__avant_error_text` slots.

### Changed

* Renamed internal-numbered test files (`tests/cases/test_http_ws_mutex.av`, `test_cli_dx.av`, `test_runtime_hardening.av`, `test_compiler_soundness.av`, `test_stdlib_additions.av`) to descriptive feature-based names and extended `tools/no-ledger-refs.sh` to guard tracked filenames as well as file contents.
* Release benchmarks: LangArena 50/50 **82.250 s** (34/50 wins, 0.90× median vs. best non-Avant, 26.70 MB avg peak RSS, 11.798 s total compile time), HTTP Method B **4,118,036 req/s** (peak 4,139,958), HTTP Method A8 **346,623 req/s**, WebSocket **74,063 msg/s**, Valk GC whole process **0.548 s** (85.9 MB peak RSS), `std.sqlite` **349 ms**, `std.tls` **1,085 ms**, Second Half 52 tasks **100.427 s** — zero material regressions vs. `v0.59.0`.
* The compiler is built from v0.60.0.

## 0.60.0 - 2026-12-06

### Added

* `std.http` WebSocket connection identity and fallback routing (`lib/std/http.av`): exposed `WsConn.id(): Int` and `WsSender.id(): Int` so servers can map connections across `websocket_open`, `websocket`, and `websocket_close` callbacks, and added `Server.websocket_fallback`, `Server.websocket_open_fallback`, and `Server.websocket_close_fallback` for arbitrary-path WebSocket upgrades when no exact route matches.
* `std.http` in-memory request testing (`lib/std/http.av`): added optional `peer: String = ""` parameter to `Request.build(...)` so frameworks and tests can exercise reverse-proxy / CIDR trust logic in-process.
* `std.ws` custom handshake headers (`lib/std/ws.av`, `runtime/http/ws_client.c`): added optional `headers: Array(http.Header) = []` parameter to `ws.connect(...)` with RFC 9110 header validation for authenticated WebSocket handshakes (`Authorization`, `Cookie`, etc.).
* `sync.Mutex.with` shareable return values (`compiler/checker/spawn.av`, `compiler/checker.av`): aligned `leaves_mutex_with` with `copyable_for_spawn_seen` so immutable `const class` instances, handle classes, and shareable `fn` values (registered via `note_handles`) can safely leave a `Mutex.with` block.
* Regression test suite (`tests/cases/test_http_ws_mutex.av`, 13 checks) covering `Mutex.with` `const class` + shareable `fn` returns, `Request.build` `peer`, HTTP `204`/`401`/`422` wire formatting, `WsConn.id`/`WsSender.id`, `websocket_fallback`, and `ws.connect` custom headers.

### Fixed

* `std.http` server response wire formatting (`runtime/http/http_server_core.c`): added standard REST reason phrases for `401 Unauthorized`, `403 Forbidden`, `409 Conflict`, `422 Unprocessable Content`, `426 Upgrade Required`, `429 Too Many Requests`, `502 Bad Gateway`, and `504 Gateway Timeout`, and omitted `Content-Length` (forcing empty body) on `204 No Content` and `304 Not Modified` per RFC 9110 §8.6.

### Changed

* The compiler is built from v0.59.0.

## 0.59.0 - 2026-12-05

### Fixed

* Loop optimizer soundness (`compiler/mir/loops.av`): `lv_bounded_counters` now verifies via CFG reachability that every path from loop body entry back to the loop header advances the induction variable (preventing trip-count-bounded overflow-check elision on loops without guaranteed progress), uses `lp.addr_taken` (covering both `mrk_addr` and `mrk_addr_raw`) instead of a partial scan, and `lv_try_two_ptr` now requires `!lp.invariant(bnd1)` / `!lp.invariant(bnd2)` (checking address-taken invariance) and drops redundant size loads per body block via `lv_drop_sizes`.
* GC tuning build (`runtime/avant_gc_collect.c`): fixed `-DAVANT_GC_TUNE` compilation after the rational `HEAP_FACTOR_NUM`/`HEAP_FACTOR_DEN` change.
* Regex literal-alternation fast path (`runtime/avant_re.c`): `avant_re_count` now honors `AVANT_RE_NO_JIT=1` (enabling full differential testing against PCRE2) and `AVANT_RE_COUNT_FROM` on the `ReLitAlt` fast path.
* WebSocket coalesced send (`runtime/http/ws_server.c`): explicitly bounded the `<= 256`-byte stack-buffer send fast path with `len <= chunk`.

### Added

* Optimization hardening test suite (`tests/cases/test_opt_hardening.av`, 24 checks): exercises 1-byte `Array(Bool).new(n, val)` `memset`, scalar vs. reference-carrying `Array(Struct).push` across GC, compact `Hash(String, V)` bulk-copy and tombstone `grow_to`, two-pointer `&&` loop normal/zero-iteration/exact-OOB semantics, bounded counter near-`INT64_MAX` overflow trapping, no-progress loop overflow trapping, and `Regex.count` `ReLitAlt` vs. PCRE2 semantics; verified under ASan, UBSan, TSan, `AVANT_VERDICTS=1`, `AVANT_GC_VERIFY=1`, and `AVANT_GC_STRESS=1`.

### Changed

* Full-suite benchmark reporter (`tools/bench-report.py`): `--update-benchmarks` now regenerates every measured section of `BENCHMARKS.md` from one release directory (LangArena headline + 50-row table, all 4 worst-case tables, HTTP/WebSocket, Valk GC, SQLite, and TLS), `--prev-results` prints a release-over-release regression table (including tasks that still beat C), and `--check` verifies all companion suites in addition to LangArena.
* Release benchmarks on AMD EPYC 7351P (2026-12-05, `--release --cpu=v3`): LangArena 50/50 at 82.157 s (-0.38% vs v0.58.0, 26.72 MB avg peak RSS, 11.802 s total compile time, 34/50 wins, median 0.89× best non-Avant, max 1.40×), held-out 52-task second-half suite 53/53 OK (100.141 s total wall, 46.83 MB avg peak RSS), HTTP Method A8 348,311 req/s, HTTP Method B (16-pipelined) 4,197,081 req/s, WebSocket echo 78,320 msg/s (5r × 5s median with warm-up, 4.9 MB peak RSS), Valk GC 0.551 s wall / 0.53 s elapsed (85.9 MB peak RSS, tree churn 139 ms), `std.sqlite` 357 ms (1.13× C), `std.tls` 1093 ms (1.01× C).
* The compiler is built from v0.58.0.

## 0.58.0 - 2026-12-04

### Added

* Benchmark reporting and consistency guard: `tools/bench-report.py` computes 4 worst-case diagnostic tables (worst time multiplier, worst absolute time delta, worst memory multiplier, worst absolute memory delta), regenerates the 50-row LangArena per-task and worst-time tables in `BENCHMARKS.md`, and checks `BENCHMARKS.md`, `README.md`, and `CHANGELOG.md` against the release results directory (`--check`).

### Changed

* Runtime code placement (`runtime/build.sh`, `runtime/hot.txt`): `place_hot` now emits a 4-digit slot index from `hot.txt` line order (`.avant_hot.NNNN.NAME`), enforcing the documented append-only placement invariant so adding a new hot function never shifts existing hot functions.
* Hash table runtime (`runtime/avant_hash.c`): refactored `find_bytes` to return `e >= 0` on hit or `~pos` on miss without `&e`/`&pos` stack out-parameters (removing `-fstack-protector-strong` stack canaries from String-keyed hash lookups and upserts) and added a bulk-copy fast path to `grow_to` for tombstone-free compact hashes (`Etc::Words` -15.6%, `Calculator::Interpreter` -8.3%).
* Compiler MIR and LLVM optimizations (`compiler/mir/lower_arr.av`, `compiler/mir/loops.av`, `compiler/llvm/emit_gc.av`, `runtime/avant_array.c`): lowered 1-byte `Array(T).new(n, val)` (`Bool`, `UInt8`, `Int8`) to `memset`; added bounded `i64` loop counter overflow elimination inside versioned loops (`Etc::Sieve` 2.670 s → 1.714 s, -35.8%, beating C); added two-pointer `&&` loop versioning (`while v1 <=/< bnd1 && v2 <=/< bnd2`) to hoist bounds checks and bounded increments (`Sort::Merge` 3.321 s → 2.459 s, -26.0%); skipped GC write barriers on `avant_array_push_slot` when the element buffer carries no references (`buf_tid == AVANT_TYPE_BYTES`, speeding up `Binarytrees::Arena` 1.147 s → 1.095 s and cutting its RSS 35.4 MB → 30.4 MB).
* Burrows-Wheeler and regex runtimes (`runtime/avant_array.c`, `runtime/avant_re.c`): replaced the double counting sort per prefix-doubling round in `avant_bwt_transform` with a single-pass 32-bit radix step bounded to `max_rank + 1` (`Compress::BWTEncode` 1.337 s → 0.996 s, -25.5%); added a compiled ASCII literal-alternation fast path (`ReLitAlt`) to `Regex.count` (`Etc::LogParser` 1.170 s → 0.946 s, -19.1%).
* GC peak RSS reduction (`runtime/avant_gc_internal.h`, `runtime/avant_gc_collect.c`, `runtime/avant_gc_los.c`): tightened full-GC headroom from 2.0× to 1.5×, lowered `FULL_TRIGGER_MIN` from 4 MiB to 2 MiB, capped `los_spares` caching to objects `<= 1 MiB`, and tightened young start-phase growth from 16× to 8× survivors (`Json::ParseDom` RSS 14.1 MB → 8.1 MB, -42.6%; `Etc::CacheSimulation` RSS 6.6 MB → 5.4 MB, -18.2%; `Etc::Words` RSS 8.1 MB → 6.9 MB, -14.8%; `Matmul::T8` RSS 46.4 MB → 41.4 MB, -10.8%; `Compress::LZWEncode` RSS 10.8 MB → 9.9 MB, -8.3%).
* WebSocket server & harness (`runtime/http/ws_server.c`, `bench/http/run.sh`): coalesced small WebSocket frames (`<= 256` bytes) into a single `send()` syscall instead of `sendmsg()` with 2 `iovec`s, and upgraded WebSocket benchmarking to a 5-round median with warm-up (`83,036 msg/s`, range `73,548..87,296`).
* Release benchmarks on AMD EPYC 7351P (2026-12-04, `--release --cpu=v3`): LangArena 50/50 at 82.469 s (-3.24% vs v0.57.0, 26.71 MB avg peak RSS, 11.789 s total compile time, 33/50 wins, median 0.90× best non-Avant, max 1.41×), held-out 52-task second-half suite 53/53 OK (97.947 s total wall, 47.42 MB avg peak RSS), HTTP Method A8 349,134 req/s, HTTP Method B (16-pipelined) 4,245,428 req/s, WebSocket echo 83,036 msg/s (5r median, 4.9 MB peak RSS), Valk GC 0.552 s wall / 0.53 s elapsed (85.9 MB peak RSS, tree churn 139 ms), `std.sqlite` 358 ms (1.14× C), `std.tls` 1077 ms (1.01× C).
* The compiler is built from v0.57.0.

## 0.57.0 - 2026-12-04

### Added

* Runtime diagnostics: traps now print a symbolized `%rbp` call-stack backtrace to stderr by default (bounded to 32 Avant frames, safe within mapped stack bounds via the executable's own ELF symbol table), suppressible with `AVANT_BACKTRACE=0`.
* Binary wire primitives: endianness-aware `Buf.push_u16_be/le`, `push_i32_be/le`, `push_i64_be/le`, `push_f64_be/le` and bounds-checked `Bytes.read_u16_be/le`, `read_i32_be/le`, `read_i64_be/le`, `read_f64_be/le`.
* `std.net`: minimal blocking TCP and Unix domain sockets (`TcpConn`, `TcpListener`, `UnixConn`, `NetError`) with timeouts and `read_into(buf)` and zero OpenSSL dependency.
* `std.path`: POSIX path helpers (`join`, `join_all`, `dirname`, `basename`, `ext`, `clean`, `is_abs`).
* `std.log`: structured logger (`Level`, `Logger`) with level filtering, ISO-8601 UTC timestamps, key-value text lines, and JSON-lines formatting.
* `std.sync`: shareable `AtomicInt` (`load`, `store`, `swap`, `fetch_add`, `fetch_sub`, `compare_exchange`) and `AtomicBool` (`load`, `store`, `swap`, `compare_exchange`), usable across `spawn`, HTTP handlers, and `const class` fields.
* `std.fs`: `read_bytes`, `write_bytes`, `append_bytes`, `remove_dir`, `remove_dir_all`, `temp_dir`, and `temp_file`.
* `std.crypto`: RFC 2898 `pbkdf2_hmac_sha256(password, salt, iterations, length): Bytes | CryptoError` (pure SHA-256, zero OpenSSL dependency).
* `std.zlib`: RFC 1952 `Bytes.gzip_compress(): Bytes | ZlibError` and `Bytes.gzip_uncompress(): Bytes | ZlibError`.
* `std.time`, `std.process`, `std.random`: `Time.unix_ms()`, `Time.add_ms(ms)`, `Time.diff_ms(other)`, `time.from_unix(sec)`, `time.from_unix_ms(ms)`; `process.cwd()`, `process.pid()`, `process.env_unset(name)`; `random.uuid4()`.
* CLI & fuzzing: `avant check PATH...` (frontend typecheck without codegen/linking), `avant fmt` alias + `format --stdin`, `avant test --verbose` (`-v`) and `--fail-fast`, `AVANT_CODE_SANITIZE=fuzzer` in `tools/fuzz.sh`, new `sqlite` and `tls_http` fuzz targets, and v0.55–v0.56 tokens/seeds in the frontend fuzzer.

### Fixed

* Compiler soundness: validated generic `const class` fields and recursive `const class` spawn copyability; enforced `const class` immutability across nested struct field chains, mutating struct methods, lambdas/`spawn` inside `initialize`, and string interpolation; closed shareable `fn` closure gaps for struct field mutation, mutating struct methods, interpolation, and generic closure deduplication; fixed `Array.map`/`flat_map` explicit return types and `Array.reduce` walk-mutation refusal; fixed tuple destructuring reassignability, exact arity checks, range refusal, and 1-element tuple refusal; fixed `clone_stmt`/`expand.av` preservation of `opt_chain` and `defer_expr`, shadow renaming of receiver-less calls, nested/multiline `?.` and mutating struct method refusal on `Struct?`, and `format.av` spacing for `? .`.
* Runtime, networking, SQLite & FFI hardening: added missing `leave_avant()` and `g_reply_mu` unlock on HTTP server OOM paths, `S_ISSOCK` guard before `unlink` in `listen_unix`, `SIG_DFL` reset in pre-forked worker children, 64 MiB HTTP client response cap, `gc_heap.world` unlock guard on single-threaded pin OOM, live-handle `avant_gc_is_pinned` UAF trap in `sync.Callback.from_ptr`, `sqlite3_db_mutex` locking and empty-SQL rejection + `reset` error-message preservation + `Db.transaction(immediate: true)`, OpenSSL `EINTR`/`SOCK_CLOEXEC`/30s accept handshake timeout/truncation detection, CRLF/header/IPv6/chunked-overflow/WSS preread & frame-limit hardening in `std.http` and `std.tls`.
* CLI: `avant bind` now prints usage errors to stderr and exits 1 (instead of exiting 0).

### Changed

* Uniform stdlib error contracts: every `Error` type across `lib/std/` and prelude now exposes `pub fn message: String` (including `WsClosed`, `WsSendError`, and `ReplyError`), fallible void-returning methods across `std.sqlite`, `std.tls`, `std.base64`, `std.zlib`, and `std.regex` now return `Void | ErrType` (enabling `?` and `else e`), and `Bytes.compress()` now returns `Bytes | ZlibError` instead of discarding errors.
* Release benchmarks on AMD EPYC 7351P (2026-12-04, `--release --cpu=v3`): LangArena 50/50 at 85.232 s (27.3 MB avg peak RSS, 11.770 s total compile time), HTTP Method A8 351,798 req/s, HTTP Method B (16-pipelined) 4,172,331 req/s, WebSocket echo 78,492 msg/s (4.7 MB peak RSS), Valk GC 0.527 s wall / 0.51 s elapsed (85.7 MB peak RSS, tree churn 140 ms), `std.sqlite` 348 ms (1.10× C), `std.tls` 1104 ms (1.03× C).
* The compiler is built from v0.56.0.

## 0.56.0 - 2026-12-04

### Added

* Language expressiveness: single-expression `defer expr` with implicit return/error discard (`defer stmt.close()`, `defer conn.close()`), optional chaining `?.` (`a?.field`, `a?.method(args)`, `a?.[i]`, `a?.0`, on `T?` only, with automatic optional flattening), lightweight structural value tuples `(A, B)` through arity 8 with `.0`/`.1` indexing, destructuring (`a, b = expr`, `(a, b) = expr`, `_, b = expr`, `for (k, v) in pairs`), `==`/`!=`, `Hash` keys, and `Channel` support, and safe variable shadowing in `for` loops and block/lambda parameters.
* Diagnostics: exact per-site `FILE:LINE:COL` reporting on index bounds traps (via a single cold-edge `phi` per function) and sited `_at` wrappers across all 18 previously unsited runtime-function traps.
* `std.tls`: non-allocating `Conn.read_into(buf: Buf, max: Int = 8192): Int | TlsError`, `Conn.set_read_timeout(ms)` / `Conn.set_write_timeout(ms)` (`SO_RCVTIMEO`/`SO_SNDTIMEO`), `Transfer-Encoding: chunked` decoding in HTTPS client and server, standard HTTP reason phrases, case-insensitive `header(name)` on `HttpsRequest`/`HttpsResponse`, random WSS client keys/masks with `Sec-WebSocket-Accept` verification, DNS vs. IP SAN verification, `ERR_clear_error()` hygiene, and `SIGPIPE` suppression.
* `std.sqlite`: `Stmt.bind_param_index(name): Int?` and `Stmt.col_index(name): Int?` for named-parameter and column lookups.
* `std.http`: `mode` permission parameter on `http.listen_unix` and `restart_backoff_ms` / `shutdown_timeout_ms` (with `SIGKILL` escalation) on `http.serve_workers`.
* Tooling & diagnostics: report-only intraprocedural MIR escape analysis (`AVANT_ESCAPE_REPORT=1`), `runtime/hot.txt` hysteresis updater (`tools/hot-hysteresis.py`: join ≥ 2.5%, leave < 1.5%, median of 3 profiles, append-only order), and multi-thread `sync.Callback(T)` pthread + GC + ThreadSanitizer stress tests (`tests/cases/test_ffi_callback_stress.av`).

### Changed

* GC: exit the tenured-birth phase immediately when a full collection reclaims more than 1/8 of the cycle's peak heap (`runtime/avant_gc_collect.c`).
* Release benchmarks on AMD EPYC 7351P (2026-12-04, `--release --cpu=v3`): LangArena 50/50 at 85.459 s (+0.17% vs. v0.55.0, 32/50 wins, 27.3 MB avg peak RSS, 11.779 s total compile time which is -7.0% compile time vs. v0.55.0), HTTP Method A8 349,287 req/s, HTTP Method B (16-pipelined) 4,165,927 req/s, WebSocket echo 82,733 msg/s (4.7 MB peak RSS), Valk GC 0.522 s wall / 0.50 s elapsed (85.7 MB peak RSS, tree churn 139 ms), `std.sqlite` 354 ms (1.12× C), `std.tls` 1095 ms (1.02× C).
* The compiler is built from v0.55.0.

## 0.55.0 - 2026-12-03

### Added

* Language expressiveness: struct literal field punning (`Point { x, y }`), multi-line triple-quoted strings (`"""..."""`) with automatic dedent and `${expr}` interpolation, selective imports (`import std.json { Json }`, `import mod { Name, ... }`), and inlined `Array` collection helpers (`map`, `select`, `reject`, `reduce`, `flat_map`).
* Shareable immutable classes (`const class`) and shareable `fn` closures across `spawn`, `.parallel`, `Channel`, HTTP handlers, and timers, with capture snapshotting and type-directed collection freezing.
* Recursive and union data ergonomics: nested union literal inference (`a: AnyData = ["x": 1, "y": [true, "s"]]`), `==` on unions, recursive aliases, and nilable-value `Hash`, and `json.decode`/`json.encode` for recursive aliases and JSON-kind unions.
* FFI improvements: `Ptr(Layout)[i]` indexing, 1-argument NUL-terminated `String.from_c(p)`, function-pointer fields in C layouts, `union` declarations inside `lib` blocks, `pkg = [...]` (`pkg-config`) in `[c]` manifests, and `sync.Callback(T)` for pinning shareable values and closures behind a stable `Ptr(Void)` for C `void *` callback contexts.
* `std.crypto`: `hmac_sha256`, `hmac_sha256_hex`, and `constant_time_eq`.
* `std.sync`: non-blocking and timed channel operations (`try_recv()`, `try_send(v)`, `recv(timeout_ms)`, `send(v, timeout_ms)`).
* `std.sqlite`: embedded SQLite 3.54.1 database (vendored public-domain amalgamation, linked on demand) with prepared statements, typed bind/column getters, transactions, and blocking I/O.
* `std.http`: Unix-socket server & client (`http.listen_unix`, `http.get_unix`, `http.request_unix`) and pre-forked worker supervisor (`http.serve_workers` with automatic crash respawn and signal forwarding).
* `std.tls`: OpenSSL TLS module (linked on demand with `-lssl -lcrypto`) providing TCP client + STARTTLS upgrade, TLS client & server with strict CA/hostname verification, HTTPS client & server, and WSS client & server (with multi-record frame reassembly).
* Cross-language benchmarks for the new stdlib modules (`bench/sqlite/` and `bench/tls/` in Avant, C, Rust, Go, and Crystal).

### Changed

* Performance improvements: 4-slot page-matched dead-LOS spare cache (`runtime/avant_gc_los.c`), `PinEnt` freelist and uncontended single-thread pin fast-path (`runtime/avant_gc_roots.c`), `malloc_trim(0)` on full GC (`runtime/avant_gc_collect.c`), lazy GC frame linking (`compiler/llvm/emit_gc.av`), `fastcc` for non-address-taken internal Avant functions in `--release` (`compiler/llvm/emit.av`), and `-O3` runtime builds (`runtime/build.sh`). On this machine vs. v0.53.0: Valk GC whole process 0.514 s → 0.499 s (`tree churn` 154 ms → 139 ms, -9.7%), HTTP Method B 4.11M → 4.19M req/s (peak 4.20M), and LangArena 50/50 at 85.17 s.
* The compiler is built from v0.54.0.

## 0.54.0 - 2026-12-03

### Fixed

* A delayed HTTP response (`Response.later`) now disarms uSockets' long idle timeout (`us_socket_long_timeout`) alongside the short timeout so connections with idle timeouts above 952 s are not closed while a reply is pending.
* Task stack overflows under ThreadSanitizer with generated-code instrumentation now use a 256 KiB alternate signal stack, preventing bare `SIGSEGV` crashes when TSan's signal wrapper runs on the alternate stack.
* `std.fs`: `fs.exists` and `fs.is_dir` now both query `stat()` consistently (no longer contradicting each other on `stat` errors).

### Added

* `std.fs`: `fs.try_exists(path): Bool | IoError` and `fs.try_is_dir(path): Bool | IoError` to distinguish permission/I/O/symlink-loop errors from a missing path.
* `docs/gc-invariants.md` and `docs/benchmarking.md`: collector/runtime contracts and measurement rules documented beside the code.

### Changed

* Structural refactors: split the 7,298-line `runtime/avant_http.c` monolith into seven focused modules under `runtime/http/`; extracted `ExprCtx` and `WalkState` from `Checker` (`compiler/checker.av`); split `gc_collect` (`runtime/avant_gc_collect.c`) into six phase helpers.
* Test runner and CI speedups: replaced quadratic and cubic coverage merging/LCOV writing in `compiler/cov_report.av` with hash-indexed linear lookups and switched JUnit fragment concatenation to `Buf`; ordered `[test] first` heavy files before `--shard` dealing; split `.github/workflows/diff.yml` into three parallel jobs (`fuzz`, `mutants`, `plants`) with parallel fuzz/mutant execution; enabled apt, `re2c`, and split LLVM caches across CI workflows; set 4 jobs on `v4`; made `tools/ci-local.sh` clean `src-*` build trees after green jobs and made `tools/release-check.sh` path-aware for non-code edits beside a green final.
* The compiler is built from v0.53.0.

## 0.53.0 - 2026-12-02

### Fixed: wrong results and safety

Each with the releases it affects (the first named is the oldest that can build its reproduction in `tests/released/`; the defect may be older).

* A `sort`, `reverse` or other reorder of an array through another name (an alias, a function given it) during a `for` walk of it read some elements twice and missed others (v0.37.0 or older to v0.52.0); the walk now traps at the reorder, naming the walk.
* A sort of an `Array(String)` inside a loop that reads an element at a fixed index left that read with the element from before the sort (v0.50.0 to v0.52.0).
* Tasks making their first `String`-keyed hash tables at the same moment could keep one key twice and miss keys a table held (v0.48.0 to v0.52.0).
* `std.regex`: a literal pattern's group that took no part read as set, a lazy `a.*?bc`-style pattern missed matches, and `count` counted an empty match twice (v0.48.0 to v0.52.0).
* `h[i + 1]` on a `Hash(Int, V)` read the wrapped key instead of trapping on the overflow (v0.41.0 to v0.52.0); a `UInt64` subtraction below zero did not trap where the compiler knew the left operand was not negative (v0.37.0 or older to v0.52.0).
* Two branches that each declare a name a closure captures shared one cell: a closure read the other one's value, or crashed (v0.47.0 to v0.52.0).
* A `Hash` walk that stores into a key already there at a full table skipped a key, and `delete_if` could delete one its predicate never saw; a `clear` of 65,536 keys during a walk did not trap (v0.48.0 to v0.52.0).
* `fs.walk` left out the entries of a directory it could not look into and returned no error (v0.48.0 to v0.52.0).
* After a trap recovered inside a task's large allocation, later large arrays on that thread could start with old memory instead of zeros (v0.49.0 to v0.52.0).
* A task waiting for a child process (`process.run`, `process.output`), a pipe or FIFO, `time.sleep_ms` or an HTTP or WebSocket client call (its name lookup included), or serving an HTTP server, kept its pool thread while it waited: as many such tasks as the pool had threads kept every other task from starting, for good when they waited on one of those tasks (a child waiting for a file a queued task writes, a client of a server another task serves) (v0.44.0 to v0.52.0). Such waits now give their thread back.
* Security (v0.48.0 to v0.52.0): the WebSocket server kept every byte a peer sent after failing its connection for a message past `max_message`, so a peer could grow it without bound; the HTTP server answered a request hidden behind a `CONNECT` request's `Content-Length` (request smuggling behind a pipelining proxy); `zlib.uncompress` reserved the length its input claimed before reading it (5 bytes could reserve 1 GiB).

### Changed

* `fun blocking NAME(...)`, or a `blocking { }` group in a `lib`, declares a C function that may block: while it runs, other threads collect without waiting for it and its task gives its pool thread back.
* The WebSocket client checks the server's handshake and frames and takes `max_message` (`ws.connect`, 1 MiB by default); `WsClosed.failed` is the close code the client ended the connection with (0 when it did not).
* A task pool that cannot start a thread, or whose threads all wait for good on tasks only a new thread could run, ends the program with a trap naming the cause (after a minute, `AVANT_POOL_WATCHDOG_MS`), instead of an abort or a wait for good.
* The heap limit (`AVANT_HEAP_MAX_MB`), a full heap reservation and memory the system refuses end the program like a trap, with a line naming the limit and status 1, not by `abort()`.
* Every runtime trap's message and place is listed in `tests/traps/table.txt` and checked; compile errors say what is wrong where it is and what to write.
* `Server.every` can no longer fail: a server's timers share one system timer, each period counted from the last deadline (no drift), missed periods skipped; an HTTP server under a thread limit no longer refuses or resets its first clients.
* Task-pool workers started beyond the pool's size retire after a minute idle; `eputs` and `eprint` write each line whole.
* The runtime builds on older C libraries (Ubuntu 24.04's glibc 2.39).
* Many smaller fixes in the HTTP client and server, the WebSocket client, file and process calls, the type checker and its messages.
* For contributors: sanitizer and coverage builds of the runtime, fuzzing (`tools/fuzz.sh`), a program generator for differential tests (`tools/gen-diff.sh`), and `tools/release-check.sh`.
* The README's and `BENCHMARKS.md`'s tables are this release's measurements.
* The compiler is built from v0.52.0.

## 0.52.0 - 2026-11-26

### Changed

* Removed from the prelude, each call now an error that names the new spelling (a program's own function of such a name is its own): `sha256` (`digest.sha256_hex(s.bytes)`), `str_slice` (`s[a..b]`), `buf_new` (`Buf.new()`), and `file_read`, `file_write`, `dir_list`, `file_exists`, `dir_exists`, `dir_walk`, `process_run`, `argv` and `env_get` (`std.fs` and `std.process`).
* `Buf.push_fmt_i(n)` is removed: `b.push_str("${n}")` makes the same single call. `ProcessError.new`'s fourth argument (`output`, always empty) is optional; the field leaves in a later release.
* `Json.members()` and `members(key)` walk an object's members in the document's order, one step each, as `JsonMember`s with `name` and `value`; `Json`'s `int`, `str`, `bool` and `key_at`, and `json.decode`'s scalar fields, answer in one runtime call.
* Faster compiles: the compiler compiles only the functions a program reaches (a std module's other functions are no longer compiled), and a program's link no longer runs the linker once more to learn its kind; coverage reports list the library functions a program can run.
* The compiler takes less than half the memory of 0.51.0's to build itself with `--release`: it gives back what each phase frees before the next and runs its collector with a fixed young generation.
* The collector: a program that keeps most, but not all, of what it builds no longer has its young generation promoted whole (Etc::GameOfLife-style programs faster, with less memory); large buffers of structs that hold references are tracked by cards, so a young collection scans only what a store touched; a store into an array the collector already remembers makes no call; the young generation grows past 8 MiB only once a full collection shows it pays (less peak memory).
* A `Mutex`, or a channel's `send` or `recv`, spins briefly before it sleeps in the kernel: much faster under contention.
* Adjacent byte reads of a `String` or `Bytes` are checked by one test; an optimized build keeps a local defined once as a value, not a stack slot.
* The runtime's hot routines (parsing, hashing, buffers, the collector's fast paths, the regex matchers) are placed together after the program's code, on their own page, so an unrelated change no longer moves them.
* The coverage report's lcov writer is linear in the program's size.
* Developer tools: `tools/ci-local.sh` rehearses the CI workflows in a clean container of the runner's image; `tools/hold.py` runs a measurement's parts on the machine's NUMA nodes in one hold; `tools/la-half.sh` screens LangArena's second half by instruction counts.
* The README's and `BENCHMARKS.md`'s tables are this release's measurements.
* The compiler is built from v0.51.0.

### Fixed

* `reverse` and a `String` `sort` of a large, old `Array(String)` could free a `String` the array still held, in v0.47.0 to v0.51.0.
* A crash, trap or signal right after a task started a child process no longer leaves the child running; with several tasks starting children at that moment, the program ends within about two seconds.

## 0.51.0 - 2026-11-24

### Changed

* An interpolation pushed into a `Buf` (`buf.push_str("x=${x}")`) is written into the `Buf` in place, with no `String` built for it (less memory); an insert into a `String`-keyed `Hash` or `Set` by a slice looks the key up once; `h.delete(k)` as a statement copies no value out; float parsing reads each number's text once.
* Faster graph searches: an innermost loop that may call keeps the size and storage address of the arrays it reads in registers, reading them again only after a statement that may change them; a small buffer grown by `push` no longer calls into the collector each time; the collector gives back the pages of its own work lists that recent collections no longer used.
* `sort` without a comparator is stable by construction for every element type (an `Int` beyond Int32, `UInt64`, `Float64` with -0.0, 0.0 and NaNs kept in their order, `String`), with no call to the C library's `qsort`.
* A literal regex pattern whose scanner re2c warns about runs on PCRE2, with re2c's message as a note; the other literal patterns keep their scanners.
* A compiler built by `tools/letters.sh` names its runtime in its build record and links that runtime wherever it is copied, or says it is gone.
* `avant test --file-limit SECONDS` (`AVANT_TEST_FILE_LIMIT`, default 900) stops a test process that runs too long and fails its file by name; the runner names what still runs once a minute; `avant test --only-exclusive` runs just the `[test] exclusive` files.
* Developer tools: `tools/la-count.sh` reads peak memory exactly (`tools/la-run.c`); `tools/la-modes.sh`, `tools/suite-modes.sh` and `tools/d-stress.sh` run the collector modes over LangArena, the test suite and the compiler's own build.
* The README's Benchmarks section is now four summary tables of this release's measurements: LangArena, the HTTP servers, the WebSocket servers, and Valk's garbage-collector suite (Avant, Valk, Go, D, C#, Crystal, Java); the details, the per-task and per-scenario tables and the exact peak memory beside `ru_maxrss` are in `BENCHMARKS.md`.
* The compiler is built from v0.50.0.

### Fixed

* Programs linked with lld (or a `CC` that links with it) run: the runtime's hot thread-locals are linked last, where every linker places them in the thread-local block (before, lld placed them outside it and a program could crash at its first frame); a program linked so that they fall outside it stops before `main` with a message.
* `Json.to_value` reads a large object or array in one pass, so reading untrusted JSON is linear (it was quadratic in the members).
* A client that shuts down its sending side while an answer is still to come from a task gets that answer and the requests it pipelined behind it (they were dropped).

## 0.50.0 - 2026-11-23

### Changed

* Loop nests whose inner body calls a pure function are tiled too, every result bit-identical; a tiled matrix multiply computes a panel of rows a block of columns at a time where a thread has its L2 cache to itself, with fixed sizes when the caches cannot be read. In a program that spawns, a loop that stores into an array tests the array's freeze once before the loop.
* Each function's blocks are laid out by LLVM's ext-TSP model, so an interpreter's dispatch mispredicts far less often.
* A `String` key's hash no longer clusters keys that differ in a few bytes under some per-process secrets, where a program could run many times slower in one run out of a few hundred.
* A literal regex whose matches start with one byte skips to that byte; an array of arrays read row by row loads each row once; three or more neighbouring indexes of one array, `Buf` or string are checked by one test.
* Less memory: the young generation grows only past 70% survival and starts at 1 MiB in a small program; a short-lived object placed among old ones no longer becomes old at once; a full collection falls due by allocation once promotion stops and leaves the program's large young buffers young; the large-object space returns long-free pages first and reuses resident pages first.
* `AVANT_VERIFY=1` runs the compiler's final MIR verifier and LLVM's verifier; ordinary compiles skip them (`avant test` turns it on).
* Faster compiles: the checker and the lowering look names up in indexes, and optimized builds hand LLVM a smaller program; the compiler's own builds link with mold when it is installed.
* The README's benchmark tables are this release's, at five code layouts that move the runtime's code with the program's and align innermost loops to 16 bytes at the three addresses within a line.
* The compiler is built from v0.49.0.

### Fixed

* `avant test` starts each test program directly with its environment: a test under a `TMPDIR` whose path holds `=` runs (before, it did not run and was reported as passing), and a test process that exits 0 without reaching its program's end fails.
* The collector's verifier (`AVANT_GC_VERIFY=1`) no longer stops a program after a tenured phase's retired blocks are freed and reused, and no longer checks the whole heap again after every dead large buffer.

## 0.49.0 - 2026-11-22

### Changed

* A loop nest that computes independent outputs (a matrix multiply) is computed a register tile at a time, each output summing its own products in the written order, so every result is bit-identical (the README's float section: only a NaN's sign and payload are not specified). Loops in a program that spawns drop their bounds checks as in one that does not.
* The runtime is compiled by the clang of the LLVM that compiles your program, with the same hardening (`CC=gcc sh runtime/build.sh` builds it with gcc; `tools/install-llvm.sh` also installs clang): programs whose time is in the runtime are faster. The release archive still needs only glibc 2.38.
* Less memory: a full collection comes sooner when the live data is mostly large buffers without references.
* Code generation: a `switch` becomes a jump table only from 9 cases, an `if` chain below; checked arithmetic with a constant operand, and every checked multiply, is one operation and its overflow jump; the optimizer tells object fields at different offsets apart; a write barrier skips its null test when the store goes through the holder; `--release` emits far less IR for functions holding references across many calls (faster builds, the same code).
* The README's benchmark tables are this release's, on one server, at five code layouts that move the runtime's code with the program's.
* The compiler is built from v0.48.0.

### Fixed

* Refused at compile time: a `.parallel` body that changes its element parameter, `sort_by` on an array a task reads or a walk is reading, a `lib` binding of a runtime function with another signature. An index after `delete_at`, `try_delete_at` or `delete_if` is checked again.
* An `Array` grows by `push` to its real ceiling (536,870,911 `Int`s) and past it traps naming the count and size; `Array(T).new(n)` past one object's storage traps naming the bytes.
* A crash, trap or signal stops every child process a blocking run waits on; a division by zero or an illegal instruction in C code prints one line after the program's output; `abort()` keeps the output; a change to an `Array` a task holds traps at its own file and line.
* A literal regex finds a match after or across a NUL byte in the text, and a class that matches NUL no longer reads past the text's end.
* A literal regex now matches as PCRE2 does: a class's letters match their other case only in a caseless pattern, `\b` in a class is a backspace, and a pattern the compiled scanner cannot keep exactly (`^` and `$`, a negated escape or a POSIX class inside a class, an escape such as `\x41`, `\A`, `\z`) runs on PCRE2.
* Inside a dependency, `import shared` opens the package's own `shared.av`; a release compiler run inside a clone of the repository links its own runtime.

## 0.48.0 - 2026-11-20

### Added

* `defer { ... }`; `panic(message)`; `?? exit(status)`; an error's `cause` may be a union of error types.
* `json.decode(text, T)` and `json.encode(value)`, generated at compile time, with depth and size limits; `JsonBuilder` takes any value `json.encode` writes.
* `std.fs`, `std.process` (with `process.notify` for signals), `std.bits`, `std.digest` (CRC-32 and SHA-256 on the CPU's instructions where it has them), `std.ws`; a module's last name qualifies its names (`time.now()`).
* `Hash(K, V).new(capacity)`, `Buf.new(n, byte)`, `xs.sort_by`, `xs.binary_search`, `n.to_s(base)`, `min`/`max`/`clamp`, `Bytes` hex, `split` and `strip`; a `Hash` value may be optional; `for k, v in h` walks a hash in place; `==` and `delete_if` on `Hash` and `Set`.
* An alias of a generic type, an alias used as a value, a module `const` of any value, `:name` for an enum member, `for i in a..b by -k`.
* More values cross to a task: a class instance moved into `spawn`, a class of only `Mutex` and `Channel` fields, a struct of those, `Bytes`, a C pointer inside its module.
* `std.http`: query and form parameters, `Request.build`, `Server.fallback`, `every`, `on_close`, idle timeouts, answers sent later from any task (`req.reply()`), `server.closer()`.
* `DESIGN.md`, the design contract: the numeric rules, what safe code cannot do, and each choice with its reason.

### Changed

* A block in pipes (`{ |x| ... }`) and a block after a call's parentheses are compile errors whose hint names the lambda, `(x) { ... }`; `avant format --lambdas` and `--calls` are removed.
* `std` types take their module's name (`sync.Mutex(Int)`, `json.Json`, `http.listen`); `Request`'s fields are methods; WebSocket sends return `Void | WsSendError`; `ZlibError`, `Base64Error` and `MutexError` are enums.
* Removed, each call saying the new spelling: the prelude's file, directory, argument and process functions (now `std.fs` and `std.process`), `sqrt`, `exp`, `str_slice`, `buf_new`, `has_key`, `Array.contains`, `puts_u`, `sha256`, `h.inc_slice` (write `h.inc(s[a..b])`) and the benchmark helpers.
* Refused: a function named like a builtin, `if v = x` or `else e` over an existing name, `break 2`.
* `Hash` and `Set` keep insertion order; their hashing takes a per-process seed (`AVANT_HASH_SEED`), `String` keys a keyed multiply-mix.
* A lookup written with a slice (`h[s[a..b]]`, `h.inc(s[a..b])`) reads the bytes in place and builds the key only on an insert.
* Sorting with a comparator, `sort_by` and `fn compare` is a stable run-adaptive merge sort, O(n log n) (it was quadratic).
* Memory: a local whose value is dead no longer keeps it alive; storage written at once is not zeroed first; a large array or `Buf` grows in place; `push` runs in line; the collector keeps the memory a cycle uses; module constants live outside the collector.
* Faster: float and integer printing, `std.json`, the HTTP request path (pipelined answers written in one call per batch; 23% more pipelined requests a second).
* Faster strings and lookups: short strings are allocated and copied in line; a `String`-keyed `Hash` or `Set` keeps each entry's hash in its index (4 bytes more a slot) and compares short keys in line.
* `pop` runs in line; optimized code keeps references in registers between calls.
* Traps name more: a fault in C code, an integer overflow's own line, a library precondition's calling line, a change to an array or hash a running task or walk reads.
* A program built from one commit in two checkouts is the same bytes.
* The README's benchmark tables are this release's, on one server: every LangArena task now does its references' work (each change a correction; on the tasks whose source did not change, v0.47.0's time at 0.94× its memory), and `std.http` answers the most pipelined requests a second of the eight servers, at the least memory.
* The compiler is built from v0.47.0.

### Fixed

* A large array of references grown in place could keep stale words and crash the collector.
* A stack overflow during a long write no longer cuts the last line of output.
* `std.http`: a redirect to another host sent the caller's credentials and cookies; a half-sent WebSocket frame, an `accept` loop that spun a core, a silent WebSocket with no deadline, a duplicate `Content-Type`, query decoding of invalid UTF-8.
* A program ended by SIGTERM or SIGINT lost its buffered output; a stack overflow in a C thread's callback, two modules' C layouts or opaque types of one name, zlib out of memory, a module's enum as a type argument, and a rare collector race with a just-shared buffer.

## 0.47.0 - 2026-11-18

### Added

* Lambdas are written `(x) { ... }`, as any argument; builtins taking one also take a function by name (`xs.each(show)`). The braces with pipes still work in this release; `avant format --lambdas` rewrites them.
* `for` everywhere: `for i, x in xs`, `for i in a..b by k`, bytes (`for b in s.bytes`), channels, and any type with a `next` returning `T?`.
* Strings: `contains`, `index_of`, `last_index_of`, `starts_with`, `ends_with`, `count`, `replace`, `repeat`, padding, `split` with a limit, `lines`, ASCII case, `delete_prefix`/`delete_suffix`, `s += t`, nested interpolation, code points; the searches on `Bytes` and `Buf` too.
* Slices `xs[a..b]`, `xs[a..]`, `xs[..b]`, `xs[a..=b]` on `String`, `Bytes`, `Buf` and `Array`, and the array verbs (`find`, `first`, `last`, `min_by`, `max_by`, `delete_if`, `unique`, `insert`, `delete_at`, `concat`, `a + b`, `shuffle`, `join` and more).
* Hash literals `["tea": 12]`, `Set(T)`, struct keys, any value type, and a type's own `hash`.
* Tasks: `spawn` returns any type, `?` in a task, `.join` and `.parallel` inside tasks, a derived deep `clone()`, `--avant-threads=N`.
* `Float64` math methods (`pow`, `sin`, `ln`, `round`, ...), `Int.max`/`Int.min`, bit counts, float bits; `std.time`; `std.random` (xoshiro256**, seeded or from the system's entropy); URL-safe Base64.
* C: `Ptr(T)?`, `p[i]`, `&x` out-parameters, fixed arrays in layouts, `String?` fields, `Bytes.from_c`/`String.from_c`.
* Packages carry C sources (`[c]`, with the root's `[link]` opt-in); `--lib PATH`.
* `std.http` server limits (timeouts, minimum rates, budgets, connection cap), each on by default; `std.regex` limits with `try_` forms.

### Changed

* `avant compile` builds `--release` by default; the middle build mode is gone.
* Equality and order are `fn equals` and `fn compare`; `h.has(k)` replaces `has_key`.
* A `for` variable or a lambda parameter cannot reuse an existing name; over an array of structs it is the element itself, so writes change the array.
* A `while v = f()` whose value can be an error needs `else e { ... }`.
* A project's dependencies are exactly `avant.lock`'s, checked on every compile; `avant fetch` finds `git` on `PATH`, updates in place and prunes.
* A trap in an HTTP handler fails that request (500), not the server.
* Strings know their length (string-heavy programs up to a third fewer instructions); the compiler compiling itself takes 11% fewer instructions.
* The compiler is built from v0.46.0.

### Fixed

* Index checks the compiler skipped after an array shrank through another name, or after `i -= k`.
* A method changing a struct element lost its write when the call resized or reordered the array; it now traps.
* A stack overflow prints its function and thread and exits with status 1 instead of a bare segmentation fault.
* `std.json`'s `at(i)` on an object, keys holding a zero byte; two modules' types of one name; a rare collector race with C threads; HTTP connections held by slow peers.

## 0.46.0 - 2026-11-17

### Changed

* Generated code tells the optimizer which memory accesses cannot overlap (an array's elements, its buffer reference and size, a function's locals), so loops keep them in registers across element stores: `Etc::Sieve` 8.3 s to 2.9 s in every run (it ran at either speed from one process to the next), `CLBG::Fannkuchredux` 28% faster, `Graph::AStar` 33%, `Sort::Merge` 15%.
* Generated code gives LLVM more facts: an object's fields never overlap an array's elements, its header or a local; an array's size is never negative; a checked addition, subtraction or multiplication past its overflow check does not wrap. Loops keep more values in registers: `Etc::GameOfLife` 21% faster, `Sort::Merge` 13%, `Graph::AStar` and `Etc::NeuralNet` 10%. LangArena takes 8% less time than v0.45.0 (geometric mean of the 50 tasks, on one server) at the same peak memory.
* The collector: a full collection when no old object can have died marks only what became old since the last one and what is young (the collector benchmark's churn beside a large live set counts 12.5% fewer instructions), and a growing structure whose end a local follows no longer forces a full trace.
* `avant format` indents the contents of a bracket that spans lines by one level, the closing bracket at the opening line's indent.
* Clearer errors: `unknown name m.x` with the nearest public name of the module; a `.parallel` block's capture errors name it and say what may cross to a task; a call that fits no function shows `[]` and out-of-range integer literals as written; a private field's error no longer hides a second error; a `gc.hold` block's heap-limit error names its function.
* The README gives the builtins and the standard library as reference tables, and the contributor material is in `CONTRIBUTING.md`.
* The compiler is built from v0.45.0; v0.44.0 is the oldest release that builds it (v0.41.0 was named).

### Fixed

* A string interpolation nested thousands of levels deep crashed `avant compile` and `avant format`; a nested interpolation is now refused where it opens.
* A generic type that two modules declare resolves to the one the using module sees; valid programs were refused with `ambiguous name`.
* A binary operator after a call's trailing block parses (`m.try_with { |n| n += 1 } ?? return`).
* The README's WebSocket table: `msg.text()` is a `String?`.
* Generated code reads an array's capacity atomically where a task's end can change it from another thread (a push or a frozen check raced with it).

## 0.45.0 - 2026-11-16

### Changed

* The compiler links LLVM 22.1.8 instead of 20.1.8: `--release` compiles are 12 to 20% faster, with programs as fast as before; the archive is 4.7% larger.
* The release archive is built on Ubuntu 26.04 with gcc 15.2 and LLVM 22.1.8 at the versions the benchmarks are measured with, so the published binary is the measured one (the runtime's gcc 13 had cost `Hash::CRC32` 12%). It still needs only glibc 2.38.
* Every compile is slightly faster: the lexer reads the source's size once instead of at every byte, and `avant format` no longer lexes an unchanged file twice.

### Removed

* The runtime's three exports kept for code generated by older compilers (`avant_gc_fast_ok`, `avant_gc_block`, `avant_inline_allocs`).

### Fixed

* The README's benchmark section says which build its Avant numbers are (a server build, not the published archive) and gives the published v0.44.0's own reading beside them: 0.8% less time than v0.43.0, within the spread, against the 1.7% the 0.44.0 notes give for the server build, and the same 3.5% less memory; the gap is the runtime's C compiler in the release build, not LLVM.

## 0.44.0 - 2026-11-15

### Added

* `switch` over a union's members (`case n: Int`, `case String`, `case nil`), over `Int32`, `UInt32` and `UInt64`, over a `Bool` (`case true`), with range labels (`case 'a'..='z'`) and constant labels; `a..=b`, the inclusive range, in `for` and `case`.
* `v = f() else e { ...; continue }` and `if v = f() { } else e { }` read a failure where it is handled; `fn main: Void | E` and `fn main: Int | E` print a failure to stderr and exit 1; a function may return `Void | E`, and `f() else e { ... }` and `?` read it.
* Character literals (`'a'`, `'\n'`), `0b` and `0o` literals, digit separators (`1_000_000`), the String escapes `\0`, `\xNN` and `\u{N}`, and module constants (`const max_depth = 64`, `pub const`).
* `==` and `!=` on structs, classes, arrays and optionals; `>`, `<=` and `>=` from a type's `<`, used by `sort`, `sorted`, `min` and `max`; `<` and the like on `String`; `to_s` on every scalar, enum, error and union, and a type's own `fn to_s` is what interpolation prints.
* A type may define `[]`, `[]=`, `&`, `|`, `^`, `<<`, `>>` and negation; every binary operator has its compound assignment; `type Expr = Num | Add` names a type; generic types bound their parameters (`class Top(T: Ranked)`, `E: Error`); external methods on `Int`, `Float64`, `Bool`, enums and the other scalars.
* Named arguments for parameters with defaults (`pad("ab", fill: "*")`), struct field defaults, field parameters (`fn initialize(self.start, self.stop)`), and grouping parentheses in types (`(fn(Int): Int)?`).
* An expression of literals takes its type from its context (`(2 - 1) + y` with an `Int32` `y`), `[]` as an argument takes its parameter's array type, and `b.to_i`, `to_i32`, `to_u32` and `to_u64` convert a `Bool`.
* `Hash(K, V)` with any integer, `Bool` or enum key and `Bool`, `Float64`, enum or narrow integer values; `inc` on any integer value type.
* `x.expect("why")` gives an optional's value or stops the program with the message and its position; `box.f(x)` calls the function a field holds; `f = util.helper` takes another module's function as a value.
* Modules: an external method reads its fields and calls the type's methods bare; two modules may each declare a generic type of one name, or each add a same-named method to `String`, `Bytes` or `Buf`.
* `print`, `eprint`, `eputs`, `puts()` for an empty line, `exit(status)`, `read_line()`, `file_open` (a file line by line), `dir_exists`, `dir_make`, `file_delete`, `file_size`, `dir_walk` and `process_output`.
* A poisoned `Mutex` can be read and healed: `m.poisoned`, `m.try_with { }` (`T | MutexError`, or `Void | MutexError`), `Mutex(T).new(v, recover: f)`, `m.recover(v)` and `m.clear_poison`.
* `avant format --calls FILE...` writes the parentheses into older code; `avant format` checks its own output and leaves the file alone if it would change a token.
* `gc.collect()` is a complete collection, cheap when no old object died; `AVANT_GC_PROOF=0` makes it always a full one.

### Fixed

* `std.http` client: refuses a method, URL or header that would split the request, a response with several `Content-Length` values; reads past `100 Continue` and `103 Early Hints`; skips a `Content-Length` or `Connection` header the caller passes. Server: answers 400 for a `Host` that is not `host[:port]`; a status outside 100 to 599 traps; answers of 2 GiB or more are written whole.
* `Channel` and `Mutex`: a buffered `send` on a channel that closes no longer waits forever; tasks waiting on a channel or a mutex no longer keep queued tasks from starting; `return` in a `spawn` or `.parallel` block is an error that says so.
* Data races: a `spawn` in a `switch` arm, a builtin's block or an `if` guards its captured `Array`; a `spawn` or `.parallel` over an `Array` of a class is refused; changing an `Array` a running task reads, through another name or a struct method, stops the program with a message naming the operation.
* A trap in a spawned task ends the task, not the program (see Changed); two threads trapping at once, or `exit(status)` called from a task, no longer hang the program or write its output twice.
* A program whose unjoined task traps while main ends writes its standard output once, and a line printed by `puts` is never split by another thread's write.
* Allocation no longer slows down when the runtime or a library adds thread-local variables.
* A C function declared to return a `String` may return an address inside a heap string: the result is copied, so storing it no longer crashes at the next collection.
* `avant format` no longer joins two tokens into another (`. ..` into `...`); a program nested deeper than 1,000 levels and an integer literal above `UInt64`'s range are compile errors, not compiler crashes.
* `avant fetch` after a dependency's `git` changed fetches the new source; a test program whose report cannot be written fails instead of passing.
* A field or parameter whose type name two modules declare resolves; two instances of such a generic type no longer share a constructor.
* `contains` and `index_of` compare by value for arrays of arrays, classes with `fn ==`, structs and enums; a lambda ignored the value of a final `if`/`else`; `[]` and integer literals beside a lambda argument take their parameters' types; `initialize` counts fields both branches of an `if` set; a trap in a compound assignment named the line before.

### Changed

* Every method call takes parentheses (`xs.sort()`, `s.to_i()`, `Point.new()`); only `size` and `bytes` are read without them. `avant format --calls FILE...` migrates older code.
* A function without parameters is declared `fn answer: Int`; `fn answer(): Int` and `fun f()` are refused.
* `xs.pop()` returns `T?`, `nil` on an empty array (`xs.pop().expect("...")` traps); a popped or cleared element no longer stays alive in the array.
* An `Int` and a `Float64` no longer compare or mix in an operator: write `n.to_f()` or `x.to_i()`; the error names it.
* `&`, `^` and `|` bind tighter than comparisons: `x & 1 == 0` means `(x & 1) == 0`.
* A line that only computes a value is an error (`_ = e` drops one on purpose); unary minus of an unsigned value is refused.
* A trap in a spawned task is printed when it happens and `join` gives `Int | TaskError`; a `Mutex` the task held is poisoned, its channels are closed and its arrays thawed. `dir_make` and `file_delete` return `Void | IoError`.
* `Mutex` and `Channel` are stricter: `Mutex(T).new(v)` consumes `v` and nothing from outside is stored into the guarded value; `Mutex(T)` is refused when a method of `T` keeps a reference parameter or hands out `self`; `Channel.send` copies an `Array`, refuses an `Array` of a class, and returns `false` on a closed channel.
* `count = 0` at module level is an error that suggests `const`; `Json.kind` is the enum `JsonKind`; a type name must start with a capital letter; a user-defined `!=` is refused; an `if` or `switch` giving `nil` and one `T` is a `T?`; a `Hash` type with an unsupported key or value is refused wherever it is written; `Response.head` is no longer public.
* `contains` and `index_of` compare by the element's `==` and refuse an element type without one; a method of `String`, `Bytes` or `Buf` named like a builtin is refused; a function's name followed by a block is a call with that block.
* Errors are clearer: a mistake is reported once, a misspelt name gets one suggestion, a call with wrong arguments shows the function's signature, an ambiguous type names both modules, and messages no longer name internal stages or planning labels.
* `puts` of a `String` takes the stream's lock once instead of twice.
* The task pool and `avant test`'s default `--jobs` count the CPUs the process may use (its affinity), not every processor.
* Faster and smaller programs: LangArena's 50 tasks take 1.7% less time (geometric mean) and 3.5% less peak memory than v0.43.0 built with the same toolchain. Allocation and collection are cheaper (`Binarytrees::Obj` 15% faster, `Etc::GameOfLife` 15% less memory), and a program that builds a large structure without `gc.hold` no longer traces or copies it while it builds (LangArena's `Binarytrees::Obj` without its hints, 10.59 s to 2.92 s and 166 MB to 114 MB, against the same v0.43.0).

## 0.43.0 - 2026-11-14

### Added

* `enum`: named members with numbers, `to_i`, `name`, `from_i`, `from_name`, `members`, methods, printing by name; `switch` over an enum by bare member labels, exhaustive without `else`; an enum marked `: Error` is a failure type; `avant bind` turns C enums into checked Avant enums.
* `switch` on a `String` with string-literal labels.
* `std.sync`: `Channel(T)` and `Mutex(T)` for any element type.
* `avant version` and `avant --version`; `avant test --name PATTERN`.

### Fixed

* `std.http`: requests without `Host`, with two `Host` lines or with a repeated `Content-Length` are answered 400; `Response.header` refuses names and values that would split the response; a server with several loops survives WebSocket connections opening and closing together; registering a route while serving stops the program with a message instead of misrouting.
* `std.http` client and WebSocket: `timeout_ms` covers the whole call; responses end where their framing says; HEAD and 304 have no body; non-UTF-8 bodies are sent; long or large WebSocket messages and handshakes are sent whole; closed connections answer as closed; deadlines ignore changes to the system clock.
* A program started with SIGPIPE ignored still dies by SIGPIPE on a closed pipe; a failed write to standard output stops the program with a message and status 1.
* Parameter defaults, imported generics and same-named types across modules resolve correctly.
* A young collection no longer overflows the stack on a long chain of written old objects; a `Channel` or a `Mutex` no longer leaks C memory.
* `avant test`: a failed file says how its process ended; JUnit reports stay valid XML; `.join` from a pool worker stops with a message.
* The release archive is reproducible.

### Changed

* A `for` variable cannot be assigned; `Array(T).new(n, value)` with a reference `T` is refused, and `Array(T).new(n) { |i| ... }` builds each element.
* Inside `Mutex.with` the guarded value cannot escape (passed, stored, returned or captured); as a statement it needs no trailing value, and `return`, `break`, `continue` and `?` release the lock. `Channel.send` refuses values that may not cross a task.
* `fun` signatures accept only optional references as unions.
* Every function probes its stack, so overflows through large frames always fault in the guard page.
* Allocation and collection are cheaper: a full collection takes about a third of the instructions per live object, a young collection less than a third.
* `AVANT_GC_VERIFY=1` and `AVANT_GC_STRESS=1` check more and run faster.
* The release archive includes `examples/`, the license and the third-party notices.

## 0.42.0 - 2026-11-12

### Fixed

* `std.http`: a client that disconnects with pipelined answers unread no longer ends the server; an answer the socket takes only in part is sent whole and in order (it was cut, silently); the 30-second timeout is an idle timeout (a busy keep-alive connection was closed 30 seconds after it was accepted); a request whose `Content-Length` lines disagree is answered 400.
* `std.regex`: copies of a `Regex` share its open or closed state, and using a copy of a closed `Regex` traps (it read freed memory); a match that reaches PCRE2's limits traps with the operation and the reason (it read as "no match"); deeply nested matches are answered; groups past the 63rd are read.

### Changed

* Removed: `Int64`, the `i64` literal suffix, `to_i64` and `wrap_i64`. Write `Int`, a plain literal, `to_i` and `wrap_i`.
* The README is rewritten from start to finish; `tools/readme-check.sh` compiles and runs its examples.
* `bench/http/` measures by stated methods and adds Rust hyper, Go fasthttp and Valk; `bench/valk-gc/` and `bench/valk/` hold Valk's collector and general suites.
* Building the compiler from source needs v0.41.0 or newer as the seed.

## 0.41.0 - 2026-11-12

### Added

* Errors are declared: `class ParseError: Error { message: String ... }`. In a union, `nil` and the `Error` types are the failures, and postfix `?`, if-assign and `??` all follow that rule. `"${e}"` prints an error followed by its `cause`.
* `x ?? return v`, `?? break` and `?? continue`; `while v = x { }`; binding chains `if a = x, b = y, cond { }`.
* `if` is an expression (`n = if c { 1 } else { 2 }`), and a final `if`/`else` is a function's value.
* `Int32` and `UInt32` are everyday types for dense storage: arrays at 4 bytes an element, fields, locals, arithmetic with overflow traps, `to_i32`, `to_u32`, `wrap_i32`, `wrap_u32`.
* Lambdas inside methods may use `self`, its fields and its methods.
* `Array(T).new(n, value)` fills an array with a value; `to_i(16)` parses in a base from 2 to 36.

### Changed

* `Int` is a 64-bit signed integer (it was 32-bit). `Int64` remains another name for `Int` in this release only. Integer literals adopt the type of a declared variable, a parameter, a field, a result, or either operand (`1 + x` works as `x + 1`). Shifts take `0..63` for a 64-bit value and `0..31` for a 32-bit one. C's `int` is `Int32` and `unsigned int` is `UInt32` in `fun` declarations, and `avant bind` writes them so.
* Integer conversions keep the value or trap; `wrap_i`, `wrap_i32`, `wrap_u32` and `wrap_u64` reinterpret bits. `abs` of the minimum value, an overflowing `sum` or `Hash.inc`, a byte outside 0..255 and a slice outside its string trap instead of wrapping or clamping.
* `String.to_i`, `to_u64` and `to_f` are strict and return `T?` (`"12abc".to_i` is `nil`); `Json.int` is `nil` for reals and out-of-range integers.
* Floats print their shortest round-trip text everywhere (`2.0`, `0.1`, `1e21`, `nan`, `inf`), and `puts(true)` prints `true`.
* `Array(T).new(n)` fills with the element type's zero; `now_ms` and `now_us` are 64-bit.
* An optional reference (`Node?`, `String?`, `Array(T)?`) is one pointer, `nil` the null pointer: optional fields and elements cost nothing over the reference.
* No field is ever read unset: a field starts at its type's zero, a default may be any expression, and a field with no zero must be set by `initialize` on every path, or the class is refused.
* Fields are written `self.name = ...`; inside a method, fields are read and methods called bare; a bare call that could mean a method or a function is an error.
* `file_read`, `file_write`, `dir_list`, `process_run` and `process_run_out` return their result or an `IoError` / `ProcessError` saying what failed; `process_run("ls", ...)` looks the program up on `PATH`; `file_write` returns the bytes written.
* Dropping an error is a compile error; `_ = expr` discards a value on purpose. A value at the end of a function that returns nothing is accepted.
* Traps print their site (`at file:line:col`, or `in fn (file:line:col)` for indexing and arithmetic), flush earlier output first and exit 1. `main` returning an `Int` outside 0..255 traps; a C function declared `: String` that returns NULL traps naming the function, and `avant bind` binds `char *` results as `String?`.
* `Json.parse` and `Regex.compile` errors carry the library's reason and offset; `JsonBuilder` misuse and a closed `Regex` trap. `Hash.delete` returns the removed value; `String.chars` traps on invalid UTF-8.
* `crc32_bytes` and `sha256_word0` take `Bytes`, and the checksum builtins return `Int32`; `Json.int64` is gone (`Json.int` is 64-bit).
* Code is placed on 64-byte function and 32-byte loop boundaries, so a program's speed no longer moves when unrelated code grows.
* Building the compiler from source needs v0.40.0 or newer as the seed.
* LangArena (same machine, `--release --cpu=v3`): average peak memory 25.7 → 19.9 MB with the tasks storing data at their references' widths; the tasks behind Crystal or Go went from 16 to 11.

### Fixed

* Strings, buffers and arrays have a checked size ceiling (2^31 - 1 bytes or elements; a hash 2^30 slots): growing past it traps instead of writing past the buffer, and reading a larger file is an `IoError` (`EFBIG`).
* A zero-byte object allocated at the end of a block could be taken by the collector for the next block's first object.
* `continue` inside an expression in a `for` loop no longer skips the counter; `return` inside a switch arm is checked against the function's result.
* `get` on an `Array(T?)` and `xs.get(i)` no longer stop the compiler; a C function returning a NULL `String?` no longer crashes.
* Float `min` and `max` give one answer whatever the NaN's position; `fmt_float`'s precision traps outside 0..64 instead of clamping; `1e400` is a compile error; `puts` prints a NUL byte inside a string.

## 0.40.0 - 2026-11-11

### Added

* `std.gc`: `gc.hold { ... }` runs a block without starting a collection (a collection that falls due runs when the block ends), and `gc.collect()` collects the young generation now. Most programs need neither; they help a program that builds a large structure and drops it whole.
* C interop types `Int8`, `Int16`, `UInt8`, `UInt16`, `UInt32` and `Float32` in `fun` signatures and C layouts; a value that does not fit the C type traps. `avant bind` no longer fails a header on `float`, `unsigned int`, `uint8_t` or `short`.
* `avant format` takes several files and directories; `--check` exits 1 when a file would change.
* `Buf.new` creates a buffer.

### Changed

* Fields are private to their module unless marked `pub` (C layout fields stay visible). `std` publishes the fields callers read and keeps its C handles private.
* Functions are scoped per module: two modules may export the same function name; an unqualified call that could mean either is an error naming both qualified calls, and `module.name()` picks one. A qualified call reaches only `pub` functions.
* Only a single capital letter (`T`, `K`, `V`) is an implicit type parameter; any other unknown type name is an error with a "did you mean" suggestion.
* Postfix `?` is a compile error where the function's result cannot carry the failure (it used to return `0` silently or stop the compiler).
* Every method without arguments may be called with or without `()`.
* Syntax errors name tokens (``expected `{`, found a string``) instead of printing numbers.
* A test whose check fails makes the process exit 1, even when `main` is void, returns 0 or never calls `finish`.
* `avant format` usage errors exit 1.

### Removed

* `T.bump(...)` and `nursery_reclaim()`. Use `T.new`, plus `std.gc`'s hints where a program builds a large structure it drops whole. Binarytrees::Obj and Calculator::Ast are about 1.2 times slower than with `T.bump` until `T.new` gets cheaper.

### Fixed

* An optional value that nothing assigned is always `nil` (it could read as present for types whose names sort before `Nil`).
* `h.each` no longer visits keys deleted during the walk.
* `for x in xs {` and `for i in 0..n {` followed by a typed declaration no longer fail to parse; struct literals are allowed in call arguments and array literals inside conditions.
* `for` loops in generic functions compile; two modules may export same-named classes with field defaults; a `pin` block inside a macro or a `spawn` behaves; a `pin(x) { }` block at a function's tail that returns on every path ends the function.
* A program with many errors in the resolver or checker no longer risks looping.
* A crashing `avant` or program leaves no `avant-XXXXXX` directory behind; a C thread that unregisters and calls back again no longer reads freed memory.

## 0.39.0 - 2026-11-10

### Changed

* Building the compiler from source needs v0.38.0 or newer as the seed: the compiler's own source now uses `==` on `Bool` and plain `-1` and `[...]` tails.

### Fixed

* A program with more than 20 syntax errors, or with the same error repeated, no longer makes the compiler loop forever; it stops with the errors it found.

## 0.38.0 - 2026-11-10

### Changed

* Programs with threads (`spawn`, `.parallel`, `Mutex`, `Channel`, the HTTP server) are safe when a collection runs while other threads use the heap: a collection now stops every other thread at a safe point first.
* Programs with threads allocate much faster: every thread allocates young objects in its own blocks without a lock, and write barriers take no lock (a two-thread probe went from 7.2 s to 0.5 s). Threads started by C allocate in the young generation too.
* Faster programs and less memory across LangArena: total time 41.8 → 41.6 s, average memory 27.7 → 26.4 MB. Json::Generate is 3.3 times faster (float formatting), Json::ParseMapping uses 57% less memory, and Distance::NGram is faster (one hash operation for a get followed by a set of the same key, and cheaper stack frames).
* Floats are formatted exactly without `snprintf` for ordinary values, with byte-identical output.
* `sqrt`, `fabs`, `floor` and `exp` compile to LLVM intrinsics.
* The compiler is faster with identical output: about 40% less time to emit IR, about 22% less to build the compiler in `--debug`.
* A line that starts with `[`, `-` or `+` always begins a new statement. To continue an expression on the next line, end the line before with an operator or an open bracket; a line starting with `.`, `?` or another infix operator still continues the line before. A dangling expression is a compile error that says how to continue a line.
* `release` is a keyword: a variable or function named `release` must be renamed (a name after a dot is unaffected).
* `AVANT_GC_VERIFY=1` is much faster: it re-checks at each young collection only what may have changed, with the same reports as a full check.
* `AVANT_GC_STRESS=1` also stresses programs with threads.
* C boundary (`--cc` code):
  - every C call that may block while Avant threads run must be wrapped in `avant_gc_native_begin()`/`avant_gc_native_end()`;
  - an `avant_gc_defer_enter` region no longer holds off other threads' collection policy, so a region must not wait for another thread;
  - a pointer from `avant_buf_bytes` is valid only until that `Buf` next grows;
  - a value Avant stored into a C struct field stays alive until `release`, and stays alive if C changed that field or reused the struct's memory.

### Fixed

* A C thread that calls into Avant and then exits no longer risks hanging the program, and may exit inside a callback without leaking memory.
* A `spawn`'s captured values and a `.parallel` call's context are no longer kept alive or pinned after use.
* A class may define an instance method `bump` and still use `T.bump(...)`.
* `avant fmt` no longer joins `=`, an operator, a comma or a keyword to a following parenthesized expression (`j = (r % n)` stays as written).
* User C that registers roots without its own `avant_gc_enter` stops with a clear message instead of corrupting memory.

### Added

* `release(h.name)` and `release(h)`: tell Avant that C no longer needs the strings a program stored into a C struct; they become ordinary garbage and the field reads null.
* `==` and `!=` compare two `Bool` values.
* `x.exp` for `Float64`, beside `x.exp()` and `exp(x)`.
* `--cpu=baseline|v2|v3|v4|native`: compiled programs default to x86-64-v2, while `avant run` and tests use the machine's level; a program built for a level the CPU lacks stops at startup naming the flag to rebuild with. The `avant` compiler itself stays plain x86-64.
* Runtime ABI for `--cc` code: `avant_gc_native_begin`, `avant_gc_native_end`, `avant_gc_frame_enter`, `avant_gc_frame_leave`, `avant_gc_top`.
* `AVANT_GC_VERIFY=1` reports stale `avant_buf_bytes` pointers, C changes to a field Avant stored into, and a thread that blocks a collection for longer than `AVANT_GC_VERIFY_STALL_MS` (10,000 ms by default).
* `AVANT_GC_STATS` prints the thread handshakes (`handshakes`, `pause_hs_ns`, `pause_hs_max_ns`), the large-object trims and drops, and under the verifier its mode and memory held.

## 0.37.0 - 2026-11-09

### Changed

* A new young generation: young objects are collected in place, and only blocks worth copying are moved. Small and large survivors age before they are promoted, the young size adapts to the program (4 MiB by default, up to 32 MiB), and large arrays of references are tracked by card, so a young collection rescans only the parts that changed.
* Memory and speed across LangArena: average RSS 32.8 → 27.7 MB, total time 42.3 → 41.8 s, the worst memory ratio against the reference languages 37× → 2.3× (Etc::Words: 202 → about 12 MB).
* The runtime's C helpers keep their references precisely and may collect at their own allocations. The conservative C-stack scan is gone: every root the collector sees is now precise.
* Settings:
  - a switch is `1` or `0`, a size is a whole number; anything else is reported at start-up and ignored (`AVANT_GC_VERIFY` and `AVANT_GC_STATS` need `1`);
  - `AVANT_GC_VERIFY=1` reports lost references and holds freed memory until the next collection (more memory under the verifier);
  - `AVANT_GC_STRESS=1` collects before every runtime allocation, moves every young object it can and poisons freed memory.
* C boundary (`--cc` code): every runtime helper may now collect (hash setters, `inc_slice` and `Buf` pushes included), so C code must root the references it holds across them.

### Fixed

* A `spawn` that is never joined no longer keeps its captured values alive for the rest of the program.
* A program over its heap limit stops with "heap limit" instead of running without end.

### Added

* `avant_gc_add_root` and `avant_barrier_slot` in `avant_rt.h`, for `--cc` code.

### Removed

* The settings `AVANT_NURSERY_DISCARD`, `AVANT_GC_REM_FRONTIER`, `AVANT_GC_YOUNG_SIZING`, `AVANT_GC_COPY_RESERVE` and `AVANT_GC_STACK_REWRITE` (reported at start-up if set, otherwise ignored).
* Fourteen `AVANT_GC_STATS` fields that always printed 0: `sm_walks`, `sm_hits`, `sm_sites`, `sm_left`, `cpy_peak`, `pk_from`, `pk_to`, `srv_reserve`, `prom_pinned`, `sp_calls`, `sp_collections`, `keep_cons_objects`, `keep_cons_bytes`, `keep_blocks`.
* `avant_hash_walk_tls`, and every `avant_rt.o` export outside the ABI in `avant_rt.h`.

## 0.36.0 - 2026-11-07

### Changed

* Memory:
  - a new chunked heap, about 2 MB less on average across LangArena (Etc::Words: 253 → 202 MB);
  - large objects now live in the heap;
  - idle memory is returned to the OS;
  - the compiler uses 17% less memory while compiling itself.
* JoinHandle.join may be called any number of times: every call after the first returns the same result at once.

### Fixed

* Wrong-result fixes in the collector:
  - a hash table could lose keys;
  - Array.reserve could lose elements;
  - split, fields and chars could return bad parts without the nursery;
  - stale marks after a full collection;
  - the C-stack rewrite could change a value that only looked like a pointer;
  - collections could run inside protected regions near the heap limit.

### Added

* AVANT_HEAP_RESERVE_GB, the size of the heap's address reservation, 64 GiB by default.
* AVANT_GC_STRESS=1, a testing mode.

### Removed

* The AVANT_NURSERY_STACK diagnostic.

## 0.35.0 - 2026-11-05

### Changed

* A new back end: the compiler lowers the checked program to its own mid-level IR (MIR), emits LLVM IR from it, and compiles that with the LLVM 20 linked into `avant`; `cc` links the object with the runtime as before. There is no `myc-llvm` process any more and no backend to look up: the release archive no longer carries `myc-llvm` (24.7 MB instead of 40.2 MB, 67 MB unpacked instead of 152 MB), and `AVANT_MYC_LLVM` is no longer read. On the LangArena suite (one run each), `--release` programs ran 18% faster than on the old back end with the same memory, and compiling them took under half the time. The garbage collector's roots are kept precisely in every mode.
* `avant dump FILE.av` prints the program's MIR (it printed myc IR).
* Programs the old back end rejected or got wrong now compile and run: a struct passed to or returned from C by value follows the C calling convention; `T` or `nil` passed where `T?` is expected (struct literal fields, plain function and method parameters), a union into a wider union, and postfix `?` on a union success type convert as the checker allows; `continue` in an `each` or `any` block goes on with the next element (it looped forever); a block parameter or a `T?` captured by a lambda, a pinned `fn` value, and a lambda capturing a `.parallel` block parameter compile; a `return` inside a `pin` block no longer leaks the pin; a compound field store evaluates its holder once (`next().n += 1` called `next` twice); `process_run` evaluates its arguments left to right; the `.parallel` context is no longer leaked per call; coverage counts the statements of multi-label `switch` arms and versioned loops once.
* `pop` on an empty array stops the program with the index error, as `xs[xs.size - 1]` does, for every element type. Before, an array of numbers crashed (segmentation fault) and an array of references returned a null reference that printed `(null)`.
* `break` and `continue` cannot leave a `Mutex.with` block: it is a compile error, like `return`. Before, such a `break` hung the program.
* Arithmetic gives the mathematically correct value when one exists and traps when none does (three behavior changes):
  * A shift by an amount outside `0..width - 1`, negative amounts included, traps: `1 << n` with `n = 32` stops with `avant runtime: shift amount 32 out of range for Int (0..31)`, exit 1 (it gave 1: the amount was masked to its low 5 bits, 6 for `Int64` and `UInt64`). A literal amount outside the range, such as `x << 32`, is a compile error.
  * `Float64.to_i` of NaN, an infinity, or a value outside the `Int` range traps like integer overflow: `x.to_i` with `x = 3.0e9` stops with `avant runtime: to_i of Float64 3000000000 out of range for Int`, exit 1 (it gave -2147483648, indistinguishable from a real `Int` minimum).
  * `MIN % -1` is 0 for `Int`, as it already was for `Int64`: `(-2147483647 - 1) % -1` is 0 (it trapped with integer overflow). `MIN / -1` still traps.

### Fixed

* `name(args).member` compiles when every argument also reads as a type (`self.ts.get(ty).bits`, `f(job.flags).split(" ")`, `Money.of(o.node).c`), and a type-level function without parameters can be called in field form (`Money.zero.c`).
* A method named `bump` called on a value is that method, not the bump constructor.
* A lambda, `spawn`, or `.parallel` body is no longer inside the loops around it: `break` or `continue` there is a compile error at the statement. The body of a block builtin (`each`, `map`, ...) is a loop that `break` and `continue` can leave.
* Field defaults of generic class instances (`nil`, literals) are typed by their fields, so a `nil` default in a generic class compiles.
* With `AVANT_COVERAGE=1`, `compile` creates a missing directory of the coverage slot map before writing it.
* A pinned young object's fields are traced in every young collection, not only the first, so a young value stored into it later is no longer freed under it.

## 0.34.0 - 2026-11-05

### Added

* A one-line installer: `curl -fsSL https://github.com/avant-lang/avant/releases/latest/download/install.sh | bash`. It checks the archive's SHA-256 and the system's glibc, installs into `~/.avant`, adds it to `PATH` (or prints the line with `--no-modify-path`), and compiles and runs a hello program; a missing C compiler or C library headers are reported with the distribution's install command. `install.sh` is a release asset.
* The release archive is self-contained apart from a C compiler: `myc-llvm` links LLVM statically (safepoints v0.6.0), and `re2c` (4.6, static) ships beside `avant`, so regex literals compile to native scanners on every machine.
* `versions.txt` in the archive records `glibc-floor`, the oldest glibc the release works with (2.38 for this release's build).

### Changed

* Installing no longer needs LLVM 20, libpcre2, zlib development files, or re2c. PCRE2 10.49 and zlib 1.3.2 are compiled into the runtime (`std.regex` and `std.zlib` programs no longer link `-lpcre2-8` or `-lz`), and their symbols stay private to it.
* The compiler looks for its `myc-llvm` backend in a new order: `AVANT_MYC_LLVM` first, then the `myc-llvm` beside `avant`, then `PATH`. Before, `PATH` came first, so an explicit `AVANT_MYC_LLVM` lost to any `myc-llvm` on `PATH`. An `AVANT_MYC_LLVM` that names a missing file is now always an error. `re2c` and the `bind` helper are also looked up beside the compiler's real executable, so they are found when `avant` is started through `PATH`.

### Fixed

* `avant` no longer passes its own stdin to the tools it runs (`myc-llvm`, `cc`, `re2c`, the `bind` helper, `git`); they get `/dev/null`. `myc-llvm` reads all of a non-terminal stdin before its arguments, so piping into `avant` (`echo x | avant run prog.av`) failed with a false "does not accept the safepoints GC flags", and a compile started with an open pipe or socket as stdin (as some CI runners and editors do) hung. `avant run` now compiles the program and runs it itself, so piped input reaches the program.
* The release archive can compile programs outside a source checkout. It shipped no runtime objects, so every link failed with `cannot find ./runtime/build/avant_rt.o` (and a regex literal could not find `avant_rt.h`). The archive now carries `runtime/build/*.o` and `runtime/avant_rt.h`, and the compiler uses them when it is not run inside a checkout.
* `file_read` reads a file to its end instead of trusting the size the file reports. Files under `/proc` (which report size 0) read as empty before, and a sysfs file that reports 4096 bytes failed to read, so `avant test` used one job on such kernels (the GitHub runners among them).

## 0.33.0 - 2026-11-05

### Added

* `[test] first` in `avant.toml`: the listed test files start before the others, in the listed order.

### Changed

* `avant bind` works in a release install: the `bind` helper (`avant-bind`) ships beside `avant`, and in a checkout `sh runtime/build.sh` builds it into `runtime/build/`. Before, the command built the helper on first use into `bin/` (two files in the repository) and failed in a release install with `bind source is missing`.
* `avant test` starts a file's run as soon as that file has compiled, instead of after every file has compiled, and a free job slot takes a waiting run before a waiting compile.

### Removed

* `AVANT_THREADS`, deprecated in 0.31.0: the thread count is `--threads N` on the program's command line, else the number of online processors. The variable is no longer read.
* `compiler/lex_dump.av`. Its token, AST, and checked-tree dumps are now hidden `avant dump --tokens`, `--ast`, and `--check` modes, so the golden tests use the compiler under test instead of building a second compiler.

## 0.32.0 - 2026-11-05

### Added

* `std.testing`: `t.temp_dir` returns a new, empty directory per call, removed when the test program exits.
* `--keep-tmp` on `compile`, `run`, `test`, `fetch`, and `bind` keeps the command's temporary directory and prints its path (`AVANT_KEEP_TMP=1` does the same for a program run on its own).

### Changed

* No more files left in `/tmp` or beside sources: each command keeps its intermediate files in one private `avant-XXXXXX` directory under `$TMPDIR` (or `/tmp`), removed at exit, on errors, and on Ctrl-C or `SIGTERM`. Tools and programs the command starts get it as their `TMPDIR`.
* Objects built from `.c` files passed to `compile` go to that directory instead of beside the C source.
* The coverage report is `coverage/lcov.info` (was `lcov.info`), for `avant test --coverage` and for an instrumented program's default.
* Without `AVANT_COVERAGE_MAP`, an instrumented `compile` writes its slot map beside the binary as `OUT.covmap` (was a stamped file in `/tmp`).
* `avant test --jobs` keeps up to N test processes running and starts the next as soon as one finishes (was batches of N that waited for their slowest member), with no shell scripts in between.

### Fixed

* Ctrl-C or `SIGTERM` on `avant test` now stops every test process; before, tests kept running after the runner was interrupted.

## 0.31.0 - 2026-11-04

### Added

* `import std.http`: HTTP/1.1 server and blocking client (`Http.listen`, `Http.get`, `Http.post`, `Http.request`), linked only by programs that import it.
* WebSockets in `std.http` (`ws://` only): `server.websocket(path)`, `websocket_open`, `websocket_close`, and the `Ws.connect(url)` client.
* `--threads N` / `--threads=N` program flags set the runtime thread count and are stripped from the program's arguments.

### Changed

* The HTTP server runs one event loop per elected thread on one port; `AVANT_THREADS` remains as a deprecated fallback when no `--threads` flag is given.
* The collector keeps a server's heap near a goal set from its live set: benchmark peak RSS drops from about 220 MB to about 9 MB.

### Removed

* The `http_roundtrip` prelude function is removed with no shim. Programs use `std.http`.

### Fixed

* Struct-typed temporaries are now collector roots and the young copy rewrites forwarded pointers left on the stack; the old gap could segfault in allocation-heavy code, including the HTTP server under load.
* A lambda capturing an `if x = expr { }` binding no longer crashes the backend when the payload is a struct.

## 0.30.0 - 2026-11-04

### Added

* `import std.regex`, regex on top of PCRE2 (with re2c scanners for literal patterns), linked only by programs that import it. `Regex.compile(pattern, caseless = false)` returns `Regex | RegexError`; `re.find(text, from = 0)` returns a `Match` value with bounds, indexed and named groups, and no global match cursors; `re.count`, `re.matches`, `re.replace`, and `re.split` complete the surface. A compiled pattern is a handle released with `re.close` or a `re.scoped` block, backed by a bounded cache of compiled patterns.

### Changed

* The `re_compile`, `re_find`, `re_m0`, `re_m1`, `re_c0`, `re_c1`, and `re_count` prelude functions are removed. Programs use `std.regex`; hello no longer links PCRE2.

### Fixed

* A multi-argument call whose later argument was filled from a declared default crashed the backend (the filled argument's temporary was declared with no type). Filled arguments now take the parameter's type.

## 0.29.0 - 2026-11-04

### Changed

* Root registration is batched at frame entry, and pointer reloads after a collecting call are inline. There is no per-local or per-slot call.
* Allocation and the write barrier have inline fast paths in generated code; the runtime call remains the fallback.
* The garbage collector scans only the remembered objects that changed since the last young collection, instead of every remembered object.
* Sparse mature blocks are evacuated during full collections and freed whole.
* Nursery growth is capped by measured survival, and room for the next copy is reserved before allocation. On a binary-trees workload this holds peak heap at 33.7 MB where it previously reached 54.7 MB.
* `AVANT_GC_STATS=1` reports more counters (roots, remembered set, defragmentation, survival, peak composition, large objects). Each new collector behavior can be disabled separately for comparison: `AVANT_GC_REM_FRONTIER=0`, `AVANT_GC_DEFRAG=0`, `AVANT_GC_YOUNG_SIZING=0`, `AVANT_GC_COPY_RESERVE=0`.
* Builds and release assets use the `myc-llvm` from the safepoints v0.5.0 release, downloaded and checked by sha256.

## 0.28.0 - 2026-11-02

### Added

* `import std.json`, JSON on top of yyjson, linked only by programs that import it. `Json.parse(text)` returns `Json | JsonError`. Values walk with `get`/`at`, typed accessors (`int`, `f64`, `str`, `bool`, by key or on a node) return `T?` with a string copied only when a field is taken, `first`/`iter` scan arrays in linear time, `f64s(key)` projects a numeric field of every element into an `Array(Float64)`, `to_value` builds an explicit value tree, and `JsonBuilder` writes JSON into its own buffer or a caller-owned `Buf`. A parsed document is one collector-owned buffer: there is no `close` and no finalizer.
* Type-level functions: `fn self.name(...)` in a type body declares a function called on the type itself, as `Json.parse` is. The body has no `self`; calling a type-level function on a value, or an instance method on a type, is an error.

### Changed

* The `json_*` and `json_free` prelude functions are removed. Programs use `std.json`; hello no longer links yyjson.
* `avant test --junit PATH` again writes one testcase per check, with per-check durations, for files whose checks record them (the compiler suite and `std.testing` both do); files that record nothing keep one file-level case. `avant test` also prints each file's output as soon as that file finishes instead of after the whole run; totals, exit codes, and coverage are unchanged.

### Fixed

* A young collection could lose track of a mature object's nursery children: the remembered set was never scanned, and remembered objects that were not re-kept in a cycle were dropped from it, so fields kept pointing at reused from-space memory and programs segfaulted at small young sizes (`AVANT_YOUNG_MB=1` on a tree workload). Remembered objects are now roots for the young generation. `AVANT_GC_VERIFY=1` enables a post-copy stale-reference checker, and `tests/cases/test_gc_behavior.av` covers trees, cycles, array growth, and string churn across the collector knobs.
* The full-collection trigger no longer waits for a fixed 32 MB of mature growth: it adapts to twice the live set plus slack after each full collection. Churn with a small live set (a parsed JSON document per iteration) peaks at about a third of the former RSS; large-live-set programs keep the previous spacing.
* `avant test` now removes its temporary files (scripts, logs, result files, fragments, test binaries) as soon as their contents are read; suite runs previously leaked them into the temp directory until the filesystem filled.
* GC stats now report `peak_live`, the largest live set seen at any collection, and `AVANT_GC_VERIFY` additionally proves reachability after each young collection and reports leftover C-stack words that still name from-space.
* A zero value can now be emitted for a struct member of a union, so types such as `SomeStruct | SomeError` can be returned.
* `tests/bless_goldens.av` builds its dump tool with `--debug` (as the test harness already did), bringing a golden re-bless from about nine minutes to under a minute with identical output.

## 0.27.0 - 2026-11-02

### Changed

* `base64` moved to stdlib as `std.base64`

## 0.26.0 - 2026-11-02

### Changed

* `zlib` moved to stdlib as `std.zlib`

## 0.25.0 - 2026-11-01

### Changed
* `import std.testing` walks upward from the compiler and uses the first `lib/std/testing.av` it finds. `AVANT_ROOT` is that directory when it is set. The release still ships the file beside `avant`.
* `avant test --coverage` instruments the selected tests, writes one `lcov.info`, and prints one coverage table after the summary. `compile`, `dump`, and `run` no longer take `--coverage`.

## 0.24.2 - 2026-11-01

### Changed
* `avant test` records parallel names during the run that executes the checks, and does not start the file once only to list them.
* The compiler suite returns before its checks when the test runner is only listing parallel names, so each file runs those checks once. `avant test` in CI keeps the default job count. On a 4-CPU pin, `--jobs 1` and `--jobs 2` were slower than four jobs, and on 16 threads `--jobs 1` and `--jobs 8` were slower than the default.

## 0.24.1 - 2026-10-31

### Changed
* The compiler suite names tests and helpers for what they check. The `Channel` and `Mutex` proof is `tests/cases/test_tasks.av`.

## 0.24.0 - 2026-10-31

### Changed
* The compiler suite is `avant test`. Each file in `tests/cases/` is its own program (`test_<stem>.av`) and imports `tests/cases/harness.av`. `tests/run.av` is gone. CI uses the default job count. The instrumented coverage report is written once after the suite, from the shared hit file.

## 0.23.0 - 2026-10-31

### Added
* `avant test` discovers `test_*.av` under `tests/` and runs each file as its own program. `import std.testing` is the check library. `fn main: Int` and `fn run: Int` are the process status. Files run in parallel by default. The compiler suite stays on `tests/run.av` until a later round.

## 0.22.0 - 2026-10-30

### Changed
* The compiler's checker and codegen sources live in `compiler/checker/` and `compiler/codegen/`. A file there is imported by that path (`import checker.facts`, `import codegen.loops`, `import checker.spawn`).

## 0.21.0 - 2026-10-30

### Changed
* A keyword after a dot is a name. `import http.spawn` loads `http/spawn.av`, a clash is qualified as `http.spawn.Server`, and a member is `box.spawn`. A keyword that starts a phrase stays that keyword (`spawn { }`, `import spawn`, a function name, a field label).

## 0.20.0 - 2026-10-30

### Changed
* An import is also looked up in the directory of the file passed to `compile`, `run`, or `dump`, after the importing file's directory and before the nearest `avant.toml`. One path found twice is one file. A dependency still does not search the program that imported it. This is what lets a nested file name another file under that root (`import codegen.calls` from `compiler/checker/use.av` when the root is `compiler/main.av`).

## 0.19.0 - 2026-10-29

### Added
* Nested modules: `import http.server` loads `http/server.av`. The module name is that path. Its `pub` names enter the importer unqualified, and a clash is qualified with the full name (`http.server.Server`).

### Changed
* An import is looked up beside the importing file, then under the nearest `avant.toml`, then in fetched `deps/`. Two different files for one import are an error. A file inside a dependency is named from that checkout, with no package prefix.
* Two modules may each define a type of the same name. The types stay distinct; an unqualified use of both is an error. Emit names stay as they are unless two symbols would otherwise collide, in which case each gains its module.

## 0.18.0 - 2026-10-29

* Memory management and GC improvements on efficiency and correctness, inclusing the split of  emit_while analysis into WhilePlan helpers
* Revision of performance numbers after the changes aimed towards correctness

## 0.17.0 - 2026-10-27

### Added
* Test runner parallelism: `AVANT_TEST_JOBS=N` runs the suite across parallel shard processes (`AVANT_TEST_CASES` selects cases, `AVANT_TEST_SHARD=i/n` runs one shard); isolated cases still run alone, and each shard writes its own JUnit file.
* README Testing section, with its examples exercised by `tests/cases/testing_docs.av`.

### Changed
* Codegen splits by verb: bare `avant run` keeps `--debug`; bare `avant compile` uses myc `default` (75.5% faster at runtime on the 49-task gate scope). Explicit `--debug`/`--release`/`--final` win on either verb; `AVANT_MYC_FINAL` and `AVANT_MYC_DEBUG` no longer select codegen.
* The test suite's internal compiles pin `--debug`.

## 0.16.0 - 2026-10-27

### Added
* Packages: a project may carry `avant.toml` (`[package]` plus git-only `[dependencies]`, no registry), and `avant fetch [DIR] [--update]` clones dependencies into `deps/`, checks out the exact commits recorded in the generated `avant.lock`, and fetches transitive dependencies; the compiler then finds imported modules beside the importer first and in the fetched checkouts second, with two checkouts providing the same module name reported as an ambiguity error instead of a guess.

## 0.15.0 - 2026-10-27

### Added
* `pin(value) { ... }` pins a heap value for the block and unpins it on every way out; pins are counted, so a scoped pin never clears the process pin a C field store takes.
* C callbacks: a `lib` `fun` parameter may be an Avant `fn` type, filled by a function name or a lambda that captures nothing (libc `qsort` with an Avant comparator is the proven shape).

### Changed
* `avant bind` fails the whole header with a diagnostic and a non-zero exit for a C unsigned 32-bit type instead of silently mapping it to `Int`.
* `myc-llvm` is found on `PATH`, then beside the `avant` binary, then through `AVANT_MYC_LLVM`; the first binary found must accept the safepoints GC flags or compilation stops with an error naming the path. Release archives bundle `myc-llvm` beside `avant`, and CI verifies the seed archive by sha256 before using it.

## 0.14.0 - 2026-10-27

### Added
* `for i in a..b { ... }` (end-exclusive, bounds evaluated once) and `for x in xs { ... }` over an array, with `break`, `continue`, and `return` as in `while`; the loop variable exists only inside the loop.
* `v ?? fallback` and `v.or(fallback)` on a `T?` value: the unwrapped value, or the fallback (evaluated only when `v` is nil).
* Raw strings `r"..."`: single-line, no escapes, no interpolation.
* `String.chars` and `Bytes.chars` return one `String` per Unicode codepoint; `Bytes` traps on invalid UTF-8.
* `Array.any { |x| ... }` and `Array.all { |x| ... }` scan with a `Bool`-returning block and stop early.

### Changed
* Predicate methods return `Bool`; `Buf.starts_with` previously returned `Int`, so code comparing its result to `1` must use it as a condition instead.

## 0.13.0 - 2026-10-27

### Added
* Compile-time diagnostics: every error carries a stable code (`E1xxx`–`E6xxx` by phase), shows the source line with a caret, and the compiler reports up to 20 errors per run (plus a count of any beyond) instead of stopping at the first.
* `.get(i)` on `Array`, `String`, `Buf`, and `Bytes` returns `T?` (nil out of bounds); `avant compile` and `avant run` accept `--debug` / `--release` (a flag wins over `AVANT_MYC_FINAL` / `AVANT_MYC_DEBUG`).
* Collections: `Array.sort` / `sorted` (known element types, or any type with a comparator block; NaN last, strings in byte order), `reverse`, `contains`, `index_of`, `min` / `max` (`T?`), and `sum`; `String.split` / `fields` / `strip` family; hash `keys`, `values`, `has_key`, `get_or`, `inc`, and `each { |k, v| ... }`.
* `Bytes`, an immutable byte string distinct from `String`, with `s.bytes`, `String.from_utf8(b)` (`String?`), `size`, trapping indexing and `.get(i)`, `.slice(a, b)`, and `Buf` conversions (`to_bytes`, `to_buf`, `push_bytes`).
* Wrapping integer operators `&+`, `&-`, `&*`: the explicit spelling of unchecked arithmetic.

### Changed
* Checked semantics: integer arithmetic (including `Int64` / `UInt64` and compound assignments) and indexing on `Array`, `String`, `Buf`, and `Bytes` trap on overflow, division by zero, or an out-of-bounds index, with one stderr diagnostic and exit status 1; arithmetic and indexes the compiler proves safe carry no check.
* Compile errors print to stderr and exit non-zero; `avant run` exits with the program's status. An `Array` captured by a `spawn` block is read-only in the block, and the sender may not mutate it until join (mutation crosses through `Mutex(Array)`, `Channel`, or `.parallel`).

### Fixed
* `==` and `!=` on two `String` (and `Bytes`) values compile and compare bytes; they previously did not build at all.

## 0.12.0 - 2026-10-26

### Added
* `Buf` can be indexed. `b[i]` reads one byte as an `Int`. `b[i] = n` writes the low byte. A loop keeps that byte pointer when the buffer cannot be replaced.

### Changed
* A scalar buffer of at least 6144 bytes that is reachable only from the stack stays young. The next young collection frees it when nothing marks it. It becomes mature when a heap object points at it, or when the marked buffers are at least as large as the young limit. A live matrix is not collected before every allocation.

## 0.11.0 - 2026-10-26

### Changed
* A scalar buffer of at least 6144 bytes does not move. A young collection frees it when nothing marks it. A marked one stays and becomes mature. One freed buffer of that size can be reused. A run of live buffers is not collected before every allocation.
* A parallel loop whose numeric buffers do not move keeps those addresses for the whole loop. A buffer a young collection can still move is reloaded. An array of pointers is still reloaded.
* **ci:** `setup-apt-mirrors.sh` to choose more reliable APT mirrors in Github Workflows

## 0.10.0 - 2026-10-24

### Changed
* CI takes `myc-llvm` from the safepoints `v0.4.0` release. A new `avant-linux-x86_64.tar.gz` contains the compiler only. Set `AVANT_MYC_LLVM` to the extracted safepoints binary.
* `Array.fill` on `Int` writes `0` and `-1` as a repeated byte. Any other value is stored in wide chunks.
* A loop keeps an array's buffer across a call that cannot collect and cannot replace that buffer. `to_i`, `to_f`, `next_int`, and `fill` are such calls. `push` still reloads the buffer, because a push can grow it.
* `lcov.info` keeps a relative directory in `SF:`. `compiler/main.av` stays `compiler/main.av`, so tools like Codecov can match the file.
* The native coverage report is the compiler. The hello smoke run does not reuse the compiler's coverage map, so `lcov.info` is not replaced by `examples/hello.av`.

## 0.9.0 - 2026-10-22

### Changed
* Deleting a hash entry closes the gap in the probe sequence. A later lookup stops at an empty slot instead of walking every deleted key. A string key keeps its hash in the table, so a different hash does not compare the bytes.
* A short heap string keeps its length in the header. `String.size` reads that length and does not walk the block table.
* A young collection marks a young large object that a mature object still points at. The object stays. A large string stored in an array is not freed and reused for the next large string.

## 0.8.0 - 2026-10-22

### Changed
* `Array.fill` accepts `Bool` as well as `Int`. A `Bool` fill writes one byte per element.
* A scalar buffer larger than a block starts young. A young collection frees it when nothing marks it. A marked one stays put and becomes mature. One freed byte buffer can be reused for the next allocation of the same size.
* An assignment that allocates, and does not read the local it replaces, drops that pointer before the allocation.
* `Array.new` clears the previous buffer and header slots before it allocates.

## 0.7.0 - 2026-10-22

### Added
* `re_compile` makes a pattern handle. `re_find` searches a string from a byte index. `re_m0` and `re_m1` are the match bounds. `re_c0` and `re_c1` are the first group.
* A string literal at `re_compile` uses re2c. A computed pattern uses PCRE2. `re_count` uses PCRE2.
* `sqrt` takes one `Float64`.
* `json_gen_body` and `json_gen_into` write JSON into a buffer that the caller holds.
* `Buf.starts_with` tests one string prefix.
* `Hash.clear` removes the entries and keeps the hash.
* `Class.bump` allocates one object and does not collect. The result is `T?`.
* `nursery_reclaim` runs one young collection.

### Changed
* A young collection starts at 16 MiB. `AVANT_YOUNG_MB` sets that limit.
* A young collection does not trace mature objects.
* A store of a heap pointer records that object for the next young collection.
* A live group of objects can raise the young limit, up to 192 MiB. The collector does not move that group into mature space.
* A young collection frees a dead large object that it did not mark.
* A string stored in a mature hash buffer stays remembered.
* A worker thread allocates in mature space. A young collection cannot move that buffer.
* With one thread, a pointer-array push, pop, get, or set does not take the world lock.
* A push into spare capacity does not collect. A push that must grow collects after the store.
* `Array.fill` and `Array.clear` do not allocate.
* `sqrt`, `exp`, `re_find`, and `Hash.inc_slice` do not collect.
* A function that does not allocate does not stop for the collector.
* That function can return a heap pointer. The return does not add a root on the caller.
* `Class.bump` returns nil when another thread exists, the nursery is off, or the nursery cannot grow. `Class.new` still uses the normal allocator.
* `nursery_reclaim` frees a dead nursery. A live tree stays until that tree dies.
* `"prefix${n}"` builds one string.

## 0.6.0 - 2026-10-14

### Removed
* The Crystal host: `src/`, `spec/`, `shard.yml`, and `recovery.yml`. A published seed builds the compiler. `myc-llvm` is still built with Crystal from the safepoints shard, which is not in this repository.

### Added
* A native test that an old object keeps a stored field through a later collection (`tests/cases/safepoints.av`).

## 0.5.0 - 2026-10-14

### Changed
* The required `native` build uses the published `v0.4.0` compiler. Crystal `src/` is recovery (`recovery.yml`), not the merge gate.
* A version tag builds its compiler with that same `v0.4.0` seed and `runtime/build.sh`. `myc-llvm` is still built with Crystal.

## 0.4.0 - 2026-10-14

### Added
* `bind` and `b` on the identity compiler. The command drives `tools/bind.c` through libclang. The C visitor is unchanged.

### Changed
* The next tagged release asset is `avant-linux-x86_64.tar.gz`, with the compiler named `avant`. `release.yml` opens a draft after the suite. `v0.1.0` is left as it is.
* GitHub `seed` checks that the `v0.1.0` compiler can build today's sources and pass the suite. `native` still builds A with Crystal.

## 0.3.0 - 2026-10-14

### Added
* Formatter

### Changed
* Daily compiles pass myc-llvm `--debug`. `AVANT_MYC_DEBUG=0` restores the previous codegen. `AVANT_MYC_FINAL=1` is unchanged. Crystal `src/` still builds A at myc's default.

## 0.2.0 - 2026-10-14

### Added
* Named interfaces: a static bound `T: Show`, a nominal opt-in, and no interface values.
