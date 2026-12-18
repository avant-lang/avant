# Real World Benchmark Suite

This suite complements `bench/internals`, `bench/stdlib-parity`, `bench/http`, `bench/sqlite`, and `bench/tls` by measuring **outcome-first**, end-to-end production workloads across **Avant, C, Rust, Go, and Crystal**.

## Methodology & Honesty Rule

Every language implements the exact same input-to-output contract and is verified for identical digests/responses. Unlike algorithm-locked micro-benchmarks, each reference language uses its **fastest idiomatic, production-grade implementation** actually available in its ecosystem (including widely used third-party libraries), clearly labeled below:

- **Avant:** Pure-Avant standard library (`std.http`, `std.json`, `std.zlib`, `std.lz4`, `std.digest`, `spawn`).
- **C:** `yyjson` (JSON), `libdeflate` (gzip), `zlib` (raw DEFLATE `SYNC_FLUSH`), `pigz` (parallel gzip), `liblz4` (LZ4), OpenSSL `SHA256`, `epoll` + `SO_REUSEPORT` + `pthread`.
- **Rust:** `serde_json`, `libdeflater`, `flate2` (`zlib-rs`), `lz4_flex`, `memchr`, `rustc-hash`, `sha2`, `rayon`, `crc32fast`, `hyper` 1 + `tokio`.
- **Go:** `goccy/go-json`, `klauspost/compress`, `klauspost/pgzip`, `pierrec/lz4/v4`, `valyala/fasthttp`.
- **Crystal:** `JSON::PullParser`, `Compress::Gzip`, `Compress::Deflate`, `Digest::SHA256`, `Digest::CRC32`, `HTTP::Server`, `liblz4` FFI, `-Dpreview_mt` fibers (`CRYSTAL_WORKERS=16`).

## Workloads

- `json_ingest`: Parse 100,000 JSON records, filter active rows, aggregate count and score per department, sort keys, and verify `SHA-256`.
- `gzip_seq`: Single-threaded gzip compression and decompression of a ~16 MB mixed-entropy JSON/text corpus.
- `gzip_par`: Multi-threaded gzip compression of the ~16 MB corpus (256 KiB chunks, verified round-trip `SHA-256`).
- `deflate_sync`: 2,000 rounds of raw DEFLATE `SYNC_FLUSH` compression and decompression on a 16 KiB JSON payload (RFC 7692 WebSocket / streaming HTTP workload).
- `lz4_block`: LZ4 raw block compression and decompression of the ~16 MB corpus.
- `log_etl`: Parse 500,000 pipe-delimited HTTP access log lines, filter `200`, aggregate count and bytes per path, sort keys, and verify `SHA-256`.
- `parallel_crc`: Fan out 200,000 × 256-byte binary records (~51.2 MB) across 16 workers, compute `CRC-32`, and XOR-reduce.
- `json_api`: Multi-route HTTP/1.1 JSON API (`GET /health`, `GET /users/:id`, `POST /sum`) benchmarked with `wrk -t4 -c128 -d5s`.
- `footprint`: CLI and server binary sizes, CLI release compile time, and cold-start RSS.

## Running

```sh
ulimit -n 65536
python3 bench/real-world/run.py --avant ./bin/avant-c-llvm --rounds 3
```
